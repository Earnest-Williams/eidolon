#!/usr/bin/env python3
"""Cold-boot one package disk alternately in native and compatibility Luau."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import tempfile
from types import SimpleNamespace

from check_boot import firmware
from check_guest_package_codecs import compress, envelope, lz4
from check_guest_package_objects import CAT, POOL, obj
from check_guest_packages import current
from check_guest_worker import TOP, boot
from check_trial import require
from eid_pkg_manifest import manifest
from inspect_efs import export
from mkefs import build_image


def exercise(args, code, variables, sector):
    payload = b"return 59\n--" + b"x" * 9000
    encoded = envelope(b"EIDOLZ4\0", len(payload), compress(lz4(), payload))
    digest = hashlib.sha256(payload).hexdigest()
    entries = {"/work/recode/compact": encoded}
    manifests = {}

    def stage(name, version, data, deps=None):
        files = {"main.luau": data}
        raw = manifests[name, version] = manifest(name, version, "main.luau", files, deps)
        stem = f"/work/inbox/{name}/{version}/"
        entries.update({stem+"manifest": raw, stem+"main.luau": data})
        return name, version, hashlib.sha256(raw).hexdigest()

    pinned = stage("base", "1", payload, [])
    stage("base", "2", b"return 60\n", [])
    stage("consumer", "1", b'return require("base")+1\n', [pinned])

    with tempfile.TemporaryDirectory(prefix=f"eid59-{sector}-") as tmp:
        root = Path(tmp)
        disk = root/"state.raw"
        disk.write_bytes(build_image(480, entries))

        def session(index, native):
            selector = "guest-native-source" if native else "guest-package-recode"
            return boot(SimpleNamespace(**vars(args), selector=selector), code, variables,
                        root/f"phase-{index}", disk, sector, f"m56-{sector}-m59-handoff-{index}")

        def use(s, native, expected):
            prompt = b"luau> " if native else b"eid> "
            ready = b"EIDOLON_NATIVE_LUAU SOURCE" if native else b"EIDOLON_LUAU_READY"
            s.command("eid", prompt, ready)
            s.command('print(require("base"),require("consumer"))', prompt, f"{expected}\t60\r\n".encode())
            s.command(":quit", TOP, b"no sealed draft")

        def profile(s, expected):
            s.command("pkg runtime", TOP, b"EIDOLON_PKG_RUNTIME profile=" + expected)

        def refuse_profile(s, command, active):
            original = disk.read_bytes()
            out = s.command(command, TOP, b"EIDOLON_PKG_REFUSED runtime-profile active=" + active)
            require(b"EIDOLON_PKG_HEALTH_BEGIN" not in out and disk.read_bytes() == original,
                    "wrong-profile check entered a trial or wrote disk")

        def checked(s, command, active, result):
            out = s.command(command, TOP, result)
            require(b"EIDOLON_PKG_HEALTH_PASS profile=" + active + b"\r\n" in out,
                    "health result was not labelled with the actual runtime")

        with session(1, True) as s:
            profile(s, b"native-v2")
            refuse_profile(s, 'install-checked-for compat-v2 base 1', b"native-v2")
            refuse_profile(s, 'install-checked-for native-v1 base 1', b"native-v2")
            checked(s, 'install-checked-for native-v2 base 1 require("base")==59',
                    b"native-v2", b"INSTALLED base 1 generation=0002")
            s.command('install-checked consumer 1 require("consumer")==60', TOP, b"INSTALLED consumer 1 generation=0003")
            s.command("recode "+digest+" compact", TOP, b"published generation=0004")
            use(s, True, 59)
        with session(2, False) as s:
            profile(s, b"compat-v2")
            refuse_profile(s, 'activate-checked-for native-v2 base 1', b"compat-v2")
            s.command("object-check "+digest, TOP, b"verified codec=lz4 generation=0004")
            use(s, False, 59)
            checked(s, 'install-checked-for compat-v2 base 2 require("base")==60 and require("consumer")==60',
                    b"compat-v2", b"INSTALLED base 2 generation=0005")
            s.command("remove base 1", TOP, b"REFUSED dependency-pinned")
        with session(3, True) as s:
            use(s, True, 60)
            checked(s, 'activate-checked-for native-v2 base 1 require("base")==59 and require("consumer")==60',
                    b"native-v2", b"ACTIVATED base 1 generation=0006")
        with session(4, False) as s:
            use(s, False, 59)
            s.command("object-check "+digest, TOP, b"verified codec=lz4 generation=0006")
        gen, files = current(disk)
        require(gen == 6, "unexpected final generation")
        catalog = b"EIDCAT1\n"+b"".join(
            f"{n} 1 {hashlib.sha256(manifests[n,'1']).hexdigest()}\n".encode()
            for n in ("base","consumer"))
        expected = {CAT: catalog, "/obj/.pool": POOL, obj(payload): encoded,
                    **{f"/pkg/{n}/{v}/manifest": raw for (n,v), raw in manifests.items()}}
        with disk.open("rb") as f:
            for i, (path, data) in enumerate(expected.items()):
                dest = root/f"export-{i}"
                export(f, files[path], dest)
                require(dest.read_bytes() == data, "unexpected logical bytes: "+path)
    print(f"Q35 package disk handoff {sector}: four cold boots, both profiles write, "
          "profile-bound checks reject the wrong runtime without writes, exact dependency and LZ4 survive rollback PASS", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--only", type=int, choices=[512,4096])
    args = p.parse_args()
    code, variables = firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(exercise,args,code,variables,w) for w in ([args.only] if args.only else (512,4096))]:
            job.result()


if __name__ == "__main__":
    main()
