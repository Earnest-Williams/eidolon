#!/usr/bin/env python3
"""Run the checked-in release matrix against a fresh, trusted source archive."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import signal
import stat
import subprocess
import tempfile
from zipfile import ZipFile

REGISTER = Path("docs/release-register.json")
TERMINAL_FAILURE = re.compile(r"^\s*(?:FAIL(?:ED)?[: ]|[^\r\n]*:\s*FAIL(?:ED)?(?:\s|$))")
TERMINAL_SKIP = re.compile(r"^\s*(?:SKIP(?:PED)?\b|[^\r\n]*:\s*SKIP(?:PED)?\b|[0-9]+\s+skipped\b)", re.I)


def extract(archive, dst):
    with ZipFile(archive) as z:
        members = set()
        size = 0
        for item in z.infolist():
            p = PurePosixPath(item.filename)
            mode = item.external_attr >> 16
            kind = stat.S_IFMT(mode)
            if (p.parts[:1] != ("eidolon-os",) or ".." in p.parts or "\\" in item.filename
                or item.filename.rstrip("/") != p.as_posix() or p in members
                or kind not in (0, stat.S_IFREG, stat.S_IFDIR)
                or any(x.startswith((".","build-")) or x=="build" for x in p.parts[1:])):
                raise ValueError(f"unexpected ZIP member {item.filename!r}")
            members.add(p)
            size += item.file_size
            if size > 128*1024*1024:
                raise ValueError("archive exceeds unpacked size limit")
            dest = dst.joinpath(*p.parts)
            if item.is_dir():
                dest.mkdir(parents=True, exist_ok=True)
            else:
                dest.parent.mkdir(parents=True, exist_ok=True)
                with z.open(item) as src, dest.open("xb") as out:
                    shutil.copyfileobj(src,out)
                dest.chmod(0o644 | (mode&0o111))
    return dst/"eidolon-os"


def validate(check, code, output):
    lines = output.splitlines()
    details = {}
    for profile, pattern in check["expect"].items():
        matches = [x for x in lines if re.fullmatch(pattern,x)]
        details[profile] = {"result": "pass" if len(matches)==1 else "missing" if not matches else "duplicate",
                            "lines": matches}
    skipped = [x for x in lines if TERMINAL_SKIP.search(x)]
    failed = [x for x in lines if TERMINAL_FAILURE.search(x)]
    ok = code==0 and not skipped and not failed and all(x["result"]=="pass" for x in details.values())
    return {"passed":ok,"exit_code":code,"skip_lines":skipped,"fail_lines":failed,"profiles":details}


def matrix(raw):
    doc = json.loads(raw)
    if doc["schema"]!=1 or not doc["checks"] or not doc["claims"]:
        raise ValueError("unsupported or empty release register")
    all_refs = set()
    for ident,suite in doc["checks"].items():
        if not re.fullmatch(r"[a-z0-9-]+",ident):
            raise ValueError("invalid check identity")
        if not re.fullmatch(r"check-[a-z0-9-]+",suite["target"]) or not suite["expect"]:
            raise ValueError("invalid suite")
        for regex in suite["expect"].values():
            if not regex.endswith(" PASS") and not regex.endswith(": PASS"):
                raise ValueError("expected explicit PASS terminal")
            re.compile(regex)
    for claim in doc["claims"].values():
        refs = set(claim.get("checks",[]))
        gap = claim.get("gap")
        if not refs <= doc["checks"].keys() or (not refs and not gap):
            raise ValueError("claim has no check or explicit gap")
        all_refs |= refs
    if all_refs != doc["checks"].keys():
        raise ValueError("orphan check without an invariant")
    return doc


def select(doc: dict[str, object], only: list[str] | None) -> list[str]:
    """Return check identities to run, in register order.

    A subset is for sharding one gate run across machines. It never yields a
    full verdict: claims that rely on an unselected check are reported as
    not run rather than passed.
    """
    checks: dict[str, object] = doc["checks"]  # type: ignore[assignment]
    if not only:
        return list(checks)
    unknown: list[str] = sorted(set(only) - checks.keys())
    if unknown:
        raise ValueError(f"unknown release check(s): {', '.join(unknown)}")
    wanted: set[str] = set(only)
    return [ident for ident in checks if ident in wanted]


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--archive",type=Path,required=True)
    p.add_argument("--report",type=Path,required=True)
    p.add_argument("--scope",choices=("full","mapped"),default="full")
    p.add_argument("--jobs",type=int,default=4,choices=range(1,33),metavar="1..32")
    p.add_argument("--machine",default="pc-q35-7.2")
    p.add_argument("--only",action="append",metavar="CHECK",
                   help="run only this register check (repeatable); requires --scope mapped")
    a=p.parse_args()
    if a.only and a.scope=="full":
        p.error("--only runs a subset and cannot give a full verdict; use --scope mapped")
    archive=a.archive.resolve(strict=True)
    report=a.report.resolve()
    if archive==report:
        p.error("archive and report must be different files")
    local=(Path(__file__).resolve().parents[1]/REGISTER).read_bytes()
    doc=matrix(local)
    selected=select(doc,a.only)
    blob=archive.read_bytes()
    record={"archive":archive.name,"sha256":hashlib.sha256(blob).hexdigest(),
            "register_sha256":hashlib.sha256(local).hexdigest(),"machine":a.machine,
            "scope":a.scope,"checks":{}}
    if a.only:
        record["only"]=selected
    logdir=report.parent/(report.name+".logs")
    logdir.mkdir(parents=True,exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="eidolon-release-") as temp:
        root=extract(io.BytesIO(blob),Path(temp))
        if (root/REGISTER).read_bytes()!=local:
            raise ValueError("archive register differs from the gate being invoked")
        build="build-release"
        # Do not inherit working-tree output, overrides, or cached test receipts.
        env={k:v for k,v in os.environ.items() if k in (
            "PATH","HOME","LANG","LC_ALL","TZ","TMPDIR","OVMF_CODE","OVMF_VARS","QEMU")}
        env["LC_ALL"]="C"
        toolchain={}
        for name in ("make","cc","c++","clang","lld-link",env.get("QEMU","qemu-system-x86_64")):
            try:
                found=subprocess.run([name,"--version"],cwd=root,env=env,capture_output=True,
                                     text=True,timeout=10,check=True)
                toolchain[name]=found.stdout.splitlines()[0]
            except (OSError, subprocess.SubprocessError, IndexError):
                toolchain[name]="unavailable"
        record["toolchain"]=toolchain
        base=["make","--no-print-directory",f"-j{a.jobs}",f"OUT={build}",f"MACHINE={a.machine}",
              f"LUAU_DIR={build}/luau-0.748"]
        for ident in selected:
            suite=doc["checks"][ident]
            argv=base+[suite["target"]]
            with (logdir/f"{ident}.txt").open("w+",encoding="utf-8") as f:
                with subprocess.Popen(argv,cwd=root,env=env,stdout=f,stderr=subprocess.STDOUT,
                                      start_new_session=True) as proc:
                    try:
                        status=proc.wait(timeout=900)
                    except subprocess.TimeoutExpired:
                        os.killpg(proc.pid,signal.SIGKILL)
                        proc.wait()
                        status=124
                f.seek(0)
                result=validate(suite,status,f.read())
            record["checks"][ident]=result
            print(f"{'PASS' if result['passed'] else 'FAIL'} {ident} "
                  f"({sum(x['result']=='pass' for x in result['profiles'].values())}/{len(result['profiles'])})",
                  flush=True)
    record["claims"]={}
    for ident,claim in doc["claims"].items():
        checks=claim.get("checks",[])
        if any(x in record["checks"] and not record["checks"][x]["passed"] for x in checks):
            result="fail"
        elif any(x not in record["checks"] for x in checks):
            result="not-run"
        elif claim.get("gap"):
            result="gap"
        else:
            result="pass"
        record["claims"][ident]={**claim,"result":result}
    failed=any(not value["passed"] for value in record["checks"].values())
    gaps=[x for x,v in record["claims"].items() if v["result"]=="gap"]
    record["result"]=("FAIL" if failed else "PARTIAL" if a.only
                      else "INCOMPLETE" if gaps else "PASS")
    report.write_text(json.dumps(record,indent=2)+"\n")
    print(f"{record['result']} release gate: {len(gaps)} uncovered claims; {record['sha256']}",flush=True)
    return int(failed or bool(gaps and a.scope=="full"))


if __name__=="__main__":
    raise SystemExit(main())
