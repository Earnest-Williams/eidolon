#!/usr/bin/env python3
"""Switch a verified encoding with an old storage reader paused across commits."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import ctypes as C
import hashlib
import os
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_package_codecs import compress, envelope, literal, lz4
from check_guest_package_objects import CAT, POOL, encoded, obj
from check_guest_packages import PROMPT, current, inbox
from check_guest_worker import TOP, boot
from check_trial import require
from eid_pkg_manifest import manifest
from inspect_efs import export
from mkefs import build_image


def exercise(args, code, variables, logical):
    lib = lz4()
    with tempfile.TemporaryDirectory(prefix=f"eid49-{logical}-") as tmp:
        root = Path(tmp)
        image = root / "state.raw"
        shared = b"return {answer=49}\n--" + b"M" * 18000
        digest = hashlib.sha256(shared).hexdigest()
        files = {"main.luau": shared}
        man = manifest("switch", "1", "main.luau", files)
        compressed = compress(lib, shared)
        alternate = literal(shared)
        require(compressed != alternate, "encodings identical")
        entries = {
            "/work/recode/compact": envelope(b"EIDOLZ4\0", len(shared), compressed),
            "/work/recode/alternate": envelope(b"EIDOLZ4\0", len(shared), alternate),
            "/work/recode/wrong": envelope(b"EIDOLZ4\0", len(shared),
                                           compress(lib, shared[:-1] + b"N")),
            "/work/recode/length": encoded(shared[:-1]),
            "/work/recode/raw": encoded(shared),
        }
        entries.update(inbox("1", files, name="switch"))
        image.write_bytes(build_image(256, entries, ["/work"]))
        label = f"m49-{logical}" + ("-cut" if args.power_cut else "")

        def use(s):
            s.command("eid", PROMPT)
            s.command('print(require("switch").answer)', PROMPT, b"49\r\n")
            s.command(":quit", TOP, b"no sealed draft")

        def tick(s, n, generation):
            s.command("eid", PROMPT)
            s.command(f'fs.begin(); fs.write("churn",string.rep("{n}",3000))', PROMPT)
            s.command("fs.seal()", PROMPT)
            s.command(":quit", TOP, b"EIDOLON_GUEST_DRAFT_READY")
            s.command("commit", TOP, f"EIDOLON_GUEST_PUBLISHED generation={generation:04x}".encode())

        def snapshot(generation, flavor):
            gen, selected = current(image)
            require(gen == generation, f"unexpected root {gen}")
            expected = {"/obj/.pool": POOL, "/pkg/switch/1/manifest": man,
                        CAT: f"EIDCAT1\nswitch 1 {hashlib.sha256(man).hexdigest()}\n".encode()}
            require({p for p in selected if p.startswith("/obj/")} == {"/obj/.pool", obj(shared)},
                    "object identity changed or was duplicated")
            with image.open("rb") as f:
                for i, (path, data) in enumerate(expected.items()):
                    dest = root / f"meta-{generation}-{i}"
                    export(f, selected[path], dest)
                    require(dest.read_bytes() == data, "manifest, catalog or pool changed")
                dest = root / f"object-{generation}"
                export(f, selected[obj(shared)], dest)
                record = dest.read_bytes()
            require(record == entries[f"/work/recode/{flavor}"], "wrong selected representation")
            require(int.from_bytes(record[8:16], "little") == len(shared), "wrong envelope length")
            if flavor == "raw":
                decoded = record[16:]
            else:
                raw = C.create_string_buffer(len(shared))
                require(lib.LZ4_decompress_safe(record[16:], raw, len(record)-16, len(shared)) == len(shared),
                        "independent decode failed")
                decoded = raw.raw
            require(decoded == shared and hashlib.sha256(decoded).hexdigest() == digest,
                    "decoded bytes or ID changed")

        with boot(args, code, variables, root/"stage", image, logical, label+"-stage") as s:
            s.command("install switch 1", TOP, b"EIDOLON_PKG_INSTALLED switch 1 generation=0002")
            use(s)
            s.command("recode "+digest+" wrong", TOP, b"EIDOLON_OBJECT refused rc=02")
            s.command("recode "+digest+" length", TOP, b"EIDOLON_OBJECT refused rc=02")
            s.command("generation", TOP, b"generation 0002")
            if args.power_cut:
                s.command("codecspin", TOP, b"EIDOLON_CODEC_TIMER_ARMED")
                out = s.command("recode "+digest+" compact", TOP, b"EIDOLON_CODEC_REVOKED timer")
                require(b"EIDOLON_OBJECT refused rc=09" in out, "timed-out candidate not refused")
                s.command("generation", TOP, b"generation 0002")
                s.command("recode-cut "+digest+" compact", b"EIDOLON_PKG_CUT pre-publication")
                s.vm.kill()
                s.vm.wait(timeout=5)
        snapshot(2, "raw")

        with boot(args, code, variables, root/"switch", image, logical, label+"-switch") as s:
            s.command("object-check "+digest, TOP, b"verified codec=raw generation=0002")
            use(s)
            s.command("object-hold "+digest, TOP, b"held codec=raw generation=0002")
            s.command("object-hold "+digest, TOP, b"EIDOLON_OBJECT refused rc=08")
            s.command("recode "+digest+" compact", TOP, b"published generation=0003")
            s.command("object-check "+digest, TOP, b"verified codec=lz4 generation=0003")
            use(s)
            tick(s, 1, 4)
            tick(s, 2, 5)
            s.command("object-finish", TOP, b"resumed codec=raw generation=0005")
            s.command("object-finish", TOP, b"EIDOLON_OBJECT refused rc=0c")
            s.command("object-hold "+digest, TOP, b"held codec=lz4 generation=0005")
            s.command("object-drop", TOP, b"released generation=0005")
        snapshot(5, "compact")

        with boot(args, code, variables, root/"cold", image, logical, label+"-cold") as s:
            s.command("object-check "+digest, TOP, b"verified codec=lz4 generation=0005")
            use(s)
            s.command("recode "+digest+" alternate", TOP, b"published generation=0006")
        snapshot(6, "alternate")
        with boot(args, code, variables, root/"cold-alt", image, logical, label+"-cold-alt") as s:
            s.command("object-check "+digest, TOP, b"verified codec=lz4 generation=0006")
            use(s)

        cut = ", QEMU kill before root publication" if args.power_cut else ""
        print(f"Q35 object recode {logical}: refused wrong length/hash, raw reader survived two later commits, "
              f"new and alternate LZ4 encodings verified cold with stable manifests{cut} PASS", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--only", type=int, choices=[512, 4096])
    p.add_argument("--power-cut", action="store_true")
    p.add_argument("--native", action="store_true", help="test the native Luau profile")
    p.add_argument("--broker-fs", action="store_true", help="run against the brokered native filesystem image")
    args = p.parse_args()
    args.native = args.native or args.broker_fs
    global PROMPT
    if args.native: PROMPT = b"luau> "
    args.selector = "guest-native-broker-fs" if args.broker_fs else "guest-native-source" if args.native else "guest-package-recode"
    code, variables = firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for run in [pool.submit(exercise, args, code, variables, w) for w in
                    ([args.only] if args.only else [512, 4096])]:
            run.result()


if __name__ == "__main__":
    main()
