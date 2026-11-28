#!/usr/bin/env python3
"""Build native Luau from a fresh source copy and write a comparable receipt."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parent.parent
INPUTS = ("Makefile", "src", "guest", "shell", "tools", "vendor", "ports", "portable")
ARTIFACTS = ("build/guest/native-source.elf", "build/guest-native-source/BOOTX64.EFI")
TOOLS = ("make", "cc", "c++", "clang", "ld.lld", "lld-link", "ar",
         "readelf", "objdump", "elfedit", "tar", "python3")


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def record_tree(root, paths):
    entries = {}
    for item in paths:
        start = root / item
        files = [start] if start.is_file() else sorted(start.rglob("*"))
        for path in files:
            if path.is_file() and "__pycache__" not in path.parts:
                entries[path.relative_to(root).as_posix()] = sha(path)
    return hashlib.sha256(json.dumps(entries, sort_keys=True).encode()).hexdigest()


def capture(command, env, **kwargs):
    return subprocess.check_output(command, env=env, text=True, timeout=30, **kwargs).strip()


def tool_record(env, stage):
    ans = {}
    for name in TOOLS:
        path = shutil.which(name, path=env["PATH"])
        if not path:
            raise RuntimeError(f"required tool not found: {name}")
        # Preserve the name used to invoke multi-call tools and wrappers.
        ans[name] = {"version": capture([path, "--version"], env).splitlines()[0],
                     "launcher_sha256": sha(Path(path))}
    if capture(["c++", "-dumpmachine"], env) != "x86_64-linux-gnu":
        raise RuntimeError("native reference build requires an x86_64-linux-gnu GCC toolchain")
    for program in ("cc1", "cc1plus", "as"):
        driver = "c++" if program == "cc1plus" else "cc"
        name = capture([driver, "-print-prog-name=" + program], env)
        path = Path(name) if Path(name).is_absolute() else Path(shutil.which(name, path=env["PATH"]) or name)
        ans[program] = {"sha256": sha(path)}

    # Fingerprint compiler search trees (including transitive system headers),
    # not just version strings. This is provenance, not a bundled sysroot.
    headers = {}
    for driver, language in (("cc", "c"), ("c++", "c++")):
        probe = subprocess.run([driver, "-E", "-v", "-x", language, "-"], env=env, input="",
                               capture_output=True, text=True, check=True, timeout=30)
        collecting = False
        for line in probe.stderr.splitlines():
            if line == "#include <...> search starts here:":
                collecting = True
            elif line == "End of search list.":
                break
            elif collecting and line.startswith(" "):
                path = Path(line.strip())
                if path.is_dir() and str(path) not in headers:
                    headers[str(path)] = record_tree(path, (".",))
    if not headers:
        raise RuntimeError("could not identify GCC system header search paths")
    archives = {name: stage / "vendor" / "native-cxx-gcc14" / name
                for name in ("libstdc++.a", "libgcc_eh.a", "libgcc.a")}
    subprocess.run(["python3", "tools/check_native_cxx_archives.py",
                    "vendor/native-cxx-gcc14.sha256", *archives.values()],
                   env=env, cwd=stage, check=True)
    return {"tools": ans, "headers": headers,
            "archives": {name: sha(Path(path)) for name, path in archives.items()}}


def archive_revision(revision, workdir, stage):
    """Build a Git object, not the caller's mutable working directory."""
    commit = capture(["git", "rev-parse", "--verify", "--end-of-options",
                      revision + "^{commit}"], os.environ, cwd=ROOT)
    archive = workdir / "source.tar"
    subprocess.run(["git", "archive", "--format=tar", "--output", str(archive),
                    commit, "--", *INPUTS], cwd=ROOT, check=True)
    subprocess.run(["tar", "-xf", str(archive), "-C", str(stage)], check=True)
    archive.unlink()
    return commit


def read_receipt(path):
    data = json.loads(path.read_text())
    if not isinstance(data, dict) or data.get("schema") not in (1, 2):
        raise ValueError("unsupported native build receipt schema")
    if data["schema"] == 2 and not re.fullmatch(r"[0-9a-f]{40}|[0-9a-f]{64}",
                                                str(data.get("git_commit", ""))):
        raise ValueError("receipt has no valid Git commit")
    artifacts = data.get("artifacts")
    if (not isinstance(artifacts, dict) or set(artifacts) != set(ARTIFACTS)
            or any(not re.fullmatch(r"[0-9a-f]{64}", str(v)) for v in artifacts.values())):
        raise ValueError("receipt does not contain SHA-256 for both native artifacts")
    if not re.fullmatch(r"[0-9a-f]{64}", str(data.get("source_sha256", ""))):
        raise ValueError("receipt has no valid source snapshot digest")
    return data


def check_source(base, commit, source):
    if base.get("git_commit") != commit:
        raise ValueError(f"different Git commits: baseline {base.get('git_commit')}, local {commit}")
    if base["source_sha256"] != source:
        raise ValueError("different source snapshots: not a valid reproducibility comparison")


def check_artifacts(base, artifacts, observed):
    mismatches = [f"{name}: baseline {base['artifacts'][name]}, local {digest}"
                  for name, digest in artifacts.items() if base["artifacts"][name] != digest]
    if mismatches:
        raise ValueError("native build artifacts differ from the baseline:\n" + "\n".join(mismatches))
    same = base.get("observed_toolchain") == observed
    print(f"Native build reproduction: ELF and EFI match; observed toolchain "
          f"{'matches' if same else 'differs'} PASS", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--work-dir", type=Path, required=True, help="existing directory for a temporary clean build")
    p.add_argument("--receipt", type=Path, required=True, help="write this build's receipt")
    p.add_argument("--log", type=Path, required=True, help="write make output")
    p.add_argument("--compare", type=Path, help="compare source and artifacts with a previous receipt")
    p.add_argument("--revision", help="archive this Git commit instead of copying build inputs; "
                                      "defaults to HEAD when comparing a Git-backed receipt")
    p.add_argument("--jobs", type=int, default=4, choices=range(1, 17), metavar="1–16")
    args = p.parse_args()
    receipt, log = args.receipt.resolve(), args.log.resolve()
    if receipt == log or (args.compare and args.compare.resolve() in (receipt, log)):
        p.error("receipt, log and baseline must use separate paths")
    try:
        base = read_receipt(args.compare) if args.compare else None
    except (OSError, ValueError) as error:
        p.exit(1, f"{error}\n")
    revision = args.revision or ("HEAD" if base and base["schema"] == 2 else None)
    path = os.environ.get("PATH", os.defpath)
    path = os.pathsep.join(str(Path(part or ".").resolve()) for part in path.split(os.pathsep))
    with tempfile.TemporaryDirectory(prefix="eidolon-native-", dir=args.work_dir.resolve()) as work:
        workdir = Path(work)
        stage = workdir / "source"
        stage.mkdir()
        for name in ("home", "tmp"):
            (workdir / name).mkdir()
        env = {"PATH": path, "LC_ALL": "C", "TZ": "UTC", "SOURCE_DATE_EPOCH": "0",
               "HOME": str(workdir / "home"), "TMPDIR": str(workdir / "tmp")}
        commit = None
        if revision:
            commit = archive_revision(revision, workdir, stage)
            print(f"Native build Git source: {commit}", flush=True)
        else:
            for name in INPUTS:
                original = ROOT / name
                if original.is_dir():
                    shutil.copytree(original, stage / name, ignore=shutil.ignore_patterns("__pycache__"))
                else:
                    shutil.copy2(original, stage / name)
        source = record_tree(stage, INPUTS)
        if base:
            try:
                check_source(base, commit, source)
            except ValueError as error:
                p.exit(1, f"{error}\n")
        observed = tool_record(env, stage)
        print("Building native Luau in a fresh source and output tree", flush=True)
        with log.open("wb") as output:
            result = subprocess.run(["make", f"-j{args.jobs}", "OUT=build", "guest-native-source"],
                                    cwd=stage, env=env, stdout=output, stderr=subprocess.STDOUT)
        if result.returncode:
            raise SystemExit(f"native build failed ({result.returncode}); see {log}")
        artifacts = {name: sha(stage / name) for name in ARTIFACTS}
        result = {"schema": 1, "source_sha256": source, "artifacts": artifacts,
                  "platform": {"machine": platform.machine(), "system": platform.system()},
                  "observed_toolchain": observed}
        if commit:
            result.update(schema=2, git_commit=commit)
        receipt.write_text(json.dumps(result, sort_keys=True, indent=2) + "\n")
        for name, digest in artifacts.items():
            print(f"{digest}  {name}", flush=True)
    if base:
        try:
            check_artifacts(base, artifacts, observed)
        except ValueError as error:
            p.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
