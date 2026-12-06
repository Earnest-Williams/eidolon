import argparse
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

from check_boot import firmware
from check_guest_packages import current
from check_guest_worker import TOP, boot
from inspect_efs import export
from mkefs import build_image

ARTIFACT = "/system/xor-component"
MANIFEST = "/system/xor-build-manifest"
LOG = b"C native handoff: stream declared artifact; checked EOF.\n"
VECTOR_HASH = "f8ab458d6d662c1a29a43c51d2db74e94b04cbd28ff6c59e77c0e1eda4c2578d"
OPTIONS = (
    "--target=x86_64-none-elf", "-std=c11", "-O2", "-ffreestanding", "-fno-pie",
    "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-fno-ident",
    "-mno-red-zone", "-Wall", "-Wextra", "-Werror", "-Iguest", "-Isrc",
)


def vector_digest():
    word = 0x4C75624569646F6E
    modulus = 1 << 64
    vector = bytearray(b"EIDXOR01")
    for _ in range(11 * 128):
        word ^= word >> 12
        word ^= (word << 25) % modulus
        word ^= word >> 27
        vector += ((word * 0x2545F4914F6CDD1D) % modulus).to_bytes(8, "big")[:1]
    require(len(vector) == 1416 and sha256(vector).hexdigest() == VECTOR_HASH,
            "the independent vector serialization differs from the plan")


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def fixtures(directory):
    clang = os.environ.get("CLANG", "clang")
    linker = os.environ.get("GUEST_ELF_LINK", "ld.lld")
    runtime, jump, digest = (directory / f"{stem}.o" for stem in ("runtime", "jump", "hash"))

    def run(*cmd):
        subprocess.run(cmd, cwd=ROOT, check=True)

    run(clang, *OPTIONS, "-c", "guest/native_user.c", "-o", str(runtime))
    run(clang, OPTIONS[0], "-c", "guest/native_jump.S", "-o", str(jump))
    run(clang, *OPTIONS, "-c", "src/trial_hash.c", "-o", str(digest))
    files = {}

    def build(label, source, mode, *extra):
        obj, elf = directory / f"{label}.o", directory / f"{label}.elf"
        run(clang, *OPTIONS, f"-DJ5_MODE={mode}", "-c", source, "-o", str(obj))
        run(linker, "-T", "guest/native_user.ld", "--build-id=none", "--no-undefined",
            "-z", "max-page-size=4096", *(str(path) for path in (obj, runtime, jump, *extra)),
            "-o", str(elf))
        files[f"/work/{label}.elf"] = elf.read_bytes()

    build("builder", "tests/fixtures/j5_builder.c", 0, digest)
    for mode, name in enumerate(("good", "or", "missing", "canary", "new", "nonzero")):
        build(name, "tests/fixtures/j5_xor.c", mode)
    files["/work/invalid.elf"] = b"not an ELF"
    source_hash = sha256((ROOT / "tests/fixtures/j5_xor.c").read_bytes()).hexdigest()
    files["/work/build-record"] = f"ok; C x86_64-none-elf; recipe J5; source sha256={source_hash}\n".encode()
    files["/work/wrong-digest"] = b"d: fixture controls claimed artifact digest\n"
    files["/work/wrong-input"] = b"i: fixture controls claimed input digest\n"
    files["/work/unsealed"] = b"u: fixture leaves workspace unsealed\n"
    files["/work/fail-after-seal"] = b"e: fixture returns a failing status after sealing\n"
    files["/system/keep"] = b"unrelated state"
    require(len(files["/work/good.elf"]) > 4096, "fixture did not exercise multi-chunk handoff")
    require(len(files["/work/new.elf"]) > 256 * 1024, "replacement did not exceed the EFS draft-page budget")
    return files


def marker(kind, elf):
    return f"EIDOLON_HANDOFF_{kind} sha256={sha256(elf).hexdigest()}\r\n".encode()


def exercise(args, code, variables, root, files, sector):
    disk = root / "state.raw"
    disk.write_bytes(build_image(256, files, stable_ids=True))
    original = disk.read_bytes()
    good = files["/work/good.elf"]
    generation, _ = current(disk)
    with boot(args, code, variables, root / "live", disk, sector, f"j5-{sector}-live") as s:
        def reply(command, expected):
            return s.command(command, TOP, expected)

        def staged(candidate, record="build-record", kind=None, status=0):
            elf = files[f"/work/{candidate}.elf"]
            expected = marker("SEALED", elf) if kind is None else kind
            text = reply(f"handoff build /work/builder.elf /work/{candidate}.elf /work/{record}", expected)
            end = f"EIDOLON_LAUNCH_END status={status} reason=exit".encode()
            require(end in text, "builder did not return the expected exit status")

        def refuse(reason):
            return reply("handoff trial", f"EIDOLON_HANDOFF_REFUSED reason={reason}\r\n".encode())

        reply("handoff status", b"EIDOLON_HANDOFF_ACTIVE none\r\n")
        refuse("no-sealed-workspace")
        staged("good", "unsealed", b"EIDOLON_HANDOFF_REFUSED reason=unsealed\r\n")
        refuse("no-sealed-workspace")
        staged("good", "fail-after-seal", b"EIDOLON_HANDOFF_REFUSED reason=nonzero-exit\r\n", 1)
        refuse("no-sealed-workspace")
        staged("good")
        reply("handoff status", b"EIDOLON_HANDOFF_ACTIVE none\r\n")
        reply("handoff build /work/builder.elf /work/or.elf /work/build-record",
              b"EIDOLON_HANDOFF_REFUSED reason=sealed-workspace-pending\r\n")
        require(disk.read_bytes() == original, "build or seal wrote to the state volume")
        reply("handoff trial", marker("PROMOTED", good))
        selected, namespace = current(disk)
        require(selected == generation + 1 and ARTIFACT in namespace and MANIFEST in namespace,
                "artifact and its manifest did not publish as one generation")
        confirmed = disk.read_bytes()
        first_id = reply(f"identity {ARTIFACT}", f"identity {ARTIFACT} ".encode())
        staged("new")
        reply("handoff status", marker("ACTIVE", good))
        require(disk.read_bytes() == confirmed, "new sealed artifact changed the active binding before trial")
        new = files["/work/new.elf"]
        require(new != good, "second correct candidate is not a distinct artifact")
        reply("handoff trial", marker("PROMOTED", new))
        second_id = reply(f"identity {ARTIFACT}", f"identity {ARTIFACT} ".encode())
        require(first_id != second_id, "successful trial did not move the binding to a new identity")
        confirmed = disk.read_bytes()
        good = new

        for candidate, record, reason, execute in (
            ("or", "build-record", "wrong-result", True),
            ("missing", "build-record", "missing-result", True),
            ("canary", "build-record", "wrong-result", True),
            ("nonzero", "build-record", "nonzero-exit", True),
            ("invalid", "build-record", "unsupported-layout", False),
            ("good", "wrong-digest", "artifact-digest", False),
            ("good", "wrong-input", "input-digest", False),
        ):
            if record == "wrong-digest":
                h = bytearray(sha256(files["/work/good.elf"]).digest())
                h[0] ^= 1
                staged(candidate, record, f"EIDOLON_HANDOFF_SEALED sha256={h.hex()}\r\n".encode())
            else:
                staged(candidate, record)
            reply("handoff status", marker("ACTIVE", good))
            text = refuse(reason)
            require((b"EIDOLON_LAUNCH_END status=" in text) == execute,
                    f"{reason}: refused trial ran at the wrong stage")
            if candidate == "nonzero":
                require(b"EIDOLON_LAUNCH_END status=1 reason=exit" in text, "nonzero trial status was not recorded")
            reply("handoff run", marker("CONFIRMED", good))
            require(disk.read_bytes() == confirmed, f"{reason}: rejection or rerun changed the disk")

        reply("handoff build /work/builder.elf /system/xor-component /work/build-record",
              b"EIDOLON_HANDOFF_REFUSED reason=build-path\r\n")
        reply("run --grant write:/system/xor-component /work/good.elf",
              b"EIDOLON_LAUNCH_REFUSED reason=capability-not-granted\r\n")
    with boot(args, code, variables, root / "cold", disk, sector, f"j5-{sector}-cold") as s:
        s.command("handoff status", TOP, marker("ACTIVE", good))
        s.command("handoff run", TOP, marker("CONFIRMED", good))
    selected, namespace = current(disk)
    require(selected == generation + 2 and disk.read_bytes() == confirmed,
            "rejection, failed access or cold reread changed the promoted generation")
    expected = {
        ARTIFACT: good,
        MANIFEST: sha256(good).digest() * 2 + sha256(files["/work/build-record"]).digest() + LOG,
        "/system/keep": files["/system/keep"],
    }
    with disk.open("rb") as source:
        for i, (path, data) in enumerate(expected.items()):
            output = root / f"export-{i}"
            export(source, namespace[path], output)
            require(output.read_bytes() == data, f"wrong durable contents for {path}")
    print(f"Q35 {sector}: sealed multi-chunk build, streamed XOR binding change, seven trial refusals, "
          "unchanged confirmed bytes and cold rerun PASS", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    args.selector = "guest-build-handoff"
    args.cpu = "max"
    code, variables = firmware()
    vector_digest()
    with tempfile.TemporaryDirectory(prefix="eidolon-j5-") as temp:
        root = Path(temp)
        files = fixtures(root)
        for sector in (512, 4096):
            state = root / str(sector)
            state.mkdir()
            exercise(args, code, variables, state, files, sector)


if __name__ == "__main__":
    main()
