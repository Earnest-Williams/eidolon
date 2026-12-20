"""Build identical ELF bytes on Linux and in two fresh Eidolon build jobs."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from check_boot import firmware
from check_guest_worker import TOP, boot, require
from mkefs import build_image


def checked(*cmd, **kw):
    return subprocess.run(cmd, check=True, timeout=120, **kw).stdout


def compile_on_linux(host, source):
    built = checked(host, input=source, capture_output=True)
    require(built.startswith(b"\x7fELF"), "Linux compiler did not emit an ELF")
    return built


def check_layout(admit, path):
    report = checked(admit, path, capture_output=True)
    match = re.search(rb"\bstatic_pages=(\d+) mapped_pages=(\d+)\s*$", report)
    require(match, f"elf-admit did not describe {path}: {report!r}")
    return tuple(map(int, match.groups()))


def directory_file(directory, name, data):
    path = directory / name
    path.write_bytes(data)
    return path


def marker(kind, reference):
    return f"EIDOLON_HANDOFF_{kind} sha256={sha256(reference).hexdigest()}\r\n".encode()


def check_build(serial, cmd, success, marker_text):
    transcript = serial.command(cmd, TOP, marker_text)
    end = b"EIDOLON_LAUNCH_END status=0 reason=exit"
    require((end in transcript) == success, f"{cmd}: unexpected launch outcome {transcript!r}")
    return transcript


def exercise(args, directory):
    head = checked("git", "-C", args.lub, "rev-parse", "HEAD", capture_output=True).strip()
    require(head.decode() == args.lub_pin, f"Lub: expected {args.lub_pin}, found {head.decode()}")
    checked("git", "-C", args.lub, "diff", "--quiet", args.lub_pin, "--")
    host = directory / "host"
    admit = directory / "admit"
    checked("sh", args.lub / "tools/build_lub1_eidolon.sh", host)
    checked("sh", ROOT / "tools/build_elf_admit.sh", admit)
    generate = args.lub / "platform/eidolon/emit_handoff_source.py"
    emitter_unit = directory / "handoff-platform.lub"
    emitter_unit.write_bytes(checked("python3", generate, "--platform-unit", capture_output=True))
    emitter = directory / "emitter"
    checked("sh", args.lub / "tools/build_lub1.sh", emitter,
            env={**os.environ, "LUB1_PLATFORM_UNIT": str(emitter_unit)})
    compiler_source = checked("python3", generate, capture_output=True)
    compiler = directory / "compiler.elf"
    compiler.write_bytes(compile_on_linux(emitter, compiler_source))
    require(compile_on_linux(emitter, compiler_source) == compiler.read_bytes(),
            "the native compiler bootstrap did not reproduce")
    statics, pages = check_layout(admit, compiler)
    require(100 * 256 < statics < 192 * 256 and 1 <= pages <= 1024,
            f"fixture no longer tests a large admitted compiler: {statics}, {pages}")

    smoke = (ROOT / "tests/fixtures/lub_j8_smoke.lub").read_bytes()
    oracle = directory / "oracle.elf"
    oracle.write_bytes(compile_on_linux(host, smoke))
    reference = oracle.read_bytes()
    require(compile_on_linux(host, smoke) == reference, "the Linux reference did not reproduce")
    require(len(reference) > 4096 and reference[8] == 0, "fixture no longer exercises binary chunking")
    check_layout(admit, oracle)
    near = bytearray(reference)
    near[8] = 1
    systems = (ROOT / "tests/fixtures/lub_l9_smoke.lub").read_bytes()
    systems_reference = compile_on_linux(host, systems)
    require(compile_on_linux(host, systems) == systems_reference, "the Linux systems reference did not reproduce")
    check_layout(admit, directory_file(directory, "systems.elf", systems_reference))

    data = bytes((i * 29 + 17) & 255 for i in range(5140))
    files = {
        "/work/lub1.elf": compiler.read_bytes(),
        "/work/smoke.lub": smoke,
        "/work/bad.lub": b"systems function main(): i32 return unknown_name end\n",
        "/work/input": data,
        "/work/bad-input": bytes([data[0] ^ 1]) + data[1:],
        "/work/reference.elf": reference,
        "/work/systems.lub": systems,
        "/work/systems.elf": systems_reference,
        "/work/bad-reference.elf": bytes(near),
    }
    disk = directory / "state.raw"
    original = build_image(256, files, stable_ids=True)
    disk.write_bytes(original)
    code, variables = firmware()
    build = "handoff build --compiler /work/lub1.elf /work/smoke.lub /work/input"
    for attempt in (1, 2):
        name = f"j8-lub1-{args.sector}-{attempt}"
        with boot(args, code, variables, directory / name, disk, args.sector, name) as serial:
            if attempt == 1:
                check_build(serial, build.replace(" --compiler", ""), False,
                            b"EIDOLON_HANDOFF_REFUSED reason=out-of-memory")
                check_build(serial, build.replace("/smoke.lub", "/bad.lub"), False,
                            b"EIDOLON_HANDOFF_REFUSED reason=nonzero-exit")
                serial.command("handoff compare /work/reference.elf", TOP,
                               b"EIDOLON_HANDOFF_REFUSED reason=no-sealed-workspace")
            check_build(serial, build, True, marker("SEALED", reference))
            serial.command("handoff status", TOP, b"EIDOLON_HANDOFF_ACTIVE none")
            serial.command("handoff compare /work/bad-reference.elf", TOP,
                           b"EIDOLON_HANDOFF_REFUSED reason=different-bytes")
            serial.command("handoff compare /work/reference.elf", TOP, marker("MATCHED", reference))
            check_build(serial, "handoff run-sealed", True, marker("RAN", reference))
            serial.command("handoff discard", TOP, b"EIDOLON_HANDOFF_DISCARDED")
            serial.command("handoff run-sealed", TOP, b"EIDOLON_HANDOFF_REFUSED reason=no-sealed-workspace")
            check_build(serial, build.replace("/smoke.lub", "/systems.lub"), True, marker("SEALED", systems_reference))
            serial.command("handoff compare /work/systems.elf", TOP, marker("MATCHED", systems_reference))
            check_build(serial, "handoff run-sealed", True, marker("RAN", systems_reference))
            serial.command("handoff discard", TOP, b"EIDOLON_HANDOFF_DISCARDED")
            if attempt == 1:
                check_build(serial, build.replace("/work/input", "/work/bad-input"), True,
                            marker("SEALED", reference))
                denied = check_build(serial, "handoff run-sealed", False,
                                     b"EIDOLON_HANDOFF_REFUSED reason=nonzero-exit")
                require(b"EIDOLON_LAUNCH_END status=1 reason=exit" in denied,
                        "the sealed candidate accepted the wrong declared input")
                serial.command("handoff discard", TOP, b"EIDOLON_HANDOFF_DISCARDED")
                check_build(serial, "run --grant file:/work/input /work/reference.elf", True,
                            b"EIDOLON_LAUNCH_END status=0 reason=exit")
        require(disk.read_bytes() == original, f"{name} changed the disk")
    seed = (args.lub / "bootstrap/x86_64/lub0.s").read_bytes()
    print(f"Lub {args.lub_pin} seed-source sha256={sha256(seed).hexdigest()} "
          f"compiler-source sha256={sha256(compiler_source).hexdigest()} "
          f"compiler-elf sha256={sha256(compiler.read_bytes()).hexdigest()} "
          f"canary-source sha256={sha256(smoke).hexdigest()} trial-input sha256={sha256(data).hexdigest()}",
          flush=True)
    print(f"Q35 {args.sector}: two cold Lub builds matched {len(reference)} raw Linux bytes and executed "
          f"the checked ABI smoke from the seal (SHA-256 {sha256(reference).hexdigest()}); "
          f"the systems-type program ({len(systems_reference)} bytes: pointers, records, function values, "
          f"f64 // and %, f32) matched and ran too PASS", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lub", required=True, type=Path)
    parser.add_argument("--lub-pin", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument("--sector", required=True, type=int, choices=(512, 4096))
    args = parser.parse_args()
    args.selector, args.cpu = "guest-build-handoff", "max"
    args.lub, args.build_dir = args.lub.resolve(), args.build_dir.resolve()
    try:
        with tempfile.TemporaryDirectory(prefix="eidolon-lub-compiler-") as work:
            exercise(args, Path(work))
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
