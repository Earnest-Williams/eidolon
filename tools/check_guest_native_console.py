#!/usr/bin/env python3
"""Q35 regression for actual serial echo and bounded native Luau paste."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
from tempfile import TemporaryDirectory

from check_boot import firmware
from check_guest_native_source import PROMPT, READY
from check_guest_packages import current
from check_guest_worker import TOP, boot
from check_trial import require
from inspect_efs import export
from mkefs import build_image

PASTE = b"Paste ASCII Luau, then :end; :cancel discards input.\r\n"


def send(s, data):
    s.vm.stdin.write(data)
    s.vm.stdin.flush()


def exact(s, expected):
    got = s.wait(expected)
    require(got == expected, f"unexpected preceding bytes {got[:140]!r}")


def rejection(byte):
    return f"input rejected: unsupported byte 0x{byte:02x} (printable ASCII only)\r\n".encode()


def exercise(args, code, variables, sector):
    with TemporaryDirectory(prefix="eid-console-") as d:
        root = Path(d)
        disk = root / "state.raw"
        disk.write_bytes(build_image(224, {"/work/seed": b"baseline",
                                           "/work/caf.luau": b"return 92137"}))
        # Longer than one mailbox write, with a long physical line and indentation.
        code_lines = [b"local x = [[", b":end", b"]]", b"  return #x, 17*37"]
        lines = [b"-- " + bytes([65 + i % 26]) * 1021 for i in range(63)]
        used = sum(len(line)+1 for line in lines + code_lines)
        lines += [b"--" + b"z" * (65536-used-3)] + code_lines
        expected = b"\n".join(lines) + b"\n"
        require(len(expected) == 65536, "test must exercise the exact source ceiling")
        with boot(args, code, variables, root/"live", disk, sector, f"console-{sector}") as s:
            send(s, b"generatiX\x7fon\r\n")
            exact(s, b"generatiX\b \bon\r\n")
            require(b"generation 0001" in s.wait(TOP), "controller did not execute edited line")
            send(s,b"eid\x1b[A\r\n")
            exact(s,b"eid\a\r\n"+rejection(0x1b)+TOP)
            send(s, b"eid\r")
            exact(s, b"eid\r\n")
            require(READY in s.wait(PROMPT), "native Luau prompt")
            send(s, b"17*3X\x087\n")
            exact(s, b"17*3X\b \b7\r\n")
            exact(s, b"629\r\n"+PROMPT)

            # The first 255 bytes would be a valid statement; the tail must
            # cause rejection of the entire line, not just truncate it.
            send(s, b"never=1"+b" "*248+b"x\r")
            exact(s,b"never=1"+b" "*248+b"\a\r\n")
            require(b"input too long" in s.wait(PROMPT), "line was not refused")
            exact_after_echo = s.command("never", PROMPT)
            require(exact_after_echo == b"never\r\nnil\r\n"+PROMPT, "truncated statement ran")
            s.command(":quit",TOP)
            s.command("echo off",TOP,b"console echo off")
            s.command("eid",PROMPT,READY)
            got=s.command("17*37",PROMPT,b"629\r\n")
            require(got == b"629\r\n"+PROMPT,"silent mode produced input echo")

            send(s,b":run caf\xc3\xa9.luau\r\n")
            exact(s,rejection(0xc3)+PROMPT)
            require(s.command(":run caf.luau",PROMPT)==b"92137\r\n"+PROMPT,
                    "ASCII control fixture did not run")
            send(s,b":paste caf\xc3\xa9.luau\n")
            exact(s,rejection(0xc3)+PROMPT)
            send(s,b"\x1b[Aprint(92138)\n")
            exact(s,rejection(0x1b)+PROMPT)
            for byte in (0x00, 0x09, 0x0b, 0x80, 0xff):
                send(s,b"never=1"+bytes([byte])+b"\x08\x7f\n")
                exact(s,rejection(byte)+PROMPT)
            require(s.command("never",PROMPT)==b"nil\r\n"+PROMPT,"rejected assignment ran")

            s.command(":paste rejected.luau",PASTE)
            send(s,b"return 42\n:end\xc3\xa9\nprint(92139)\n:end\n")
            exact(s,rejection(0xc3)+b"paste rejected; no draft created\r\n"+PROMPT)
            s.command(":paste cancelled-bad.luau",PASTE)
            send(s,b"\treturn 43\n:cancel\x00\n:cancel\n")
            exact(s,rejection(0x09)+rejection(0)+b"paste cancelled\r\n"+PROMPT)
            refused=s.command(":quit",TOP)
            require(b"DRAFT_READY" not in refused,"rejected input left a draft")
            s.command("commit",TOP,b"NOT_PUBLISHED")
            gen,index=current(disk)
            require(gen==1 and "/work/rejected.luau" not in index and
                    "/work/cancelled-bad.luau" not in index,"rejected input published")
            s.command("eid",PROMPT,READY)

            for header,end in ((b":paste",b":end"),
                               (b":paste "+b"a"*72,b":end"),
                               (b":paste "+b"a"*300,b":cancel")):
                send(s,header+b"\nignored_paste_text = 9\n"+end+b"\n")
                rejected=s.wait(PROMPT)
                outcome=b"paste cancelled" if end==b":cancel" else b"paste rejected; no draft created"
                require(b"paste: invalid path" in rejected and outcome in rejected,
                        "invalid paste did not drain")
                require(s.command("ignored_paste_text",PROMPT)==b"nil\r\n"+PROMPT,
                        "the REPL evaluated rejected paste input")

            # A rejected paste must neither evaluate its body nor replace
            # the unfinished expression at the continuation prompt.
            s.command("1 +", b"...> ")
            for header,end in ((b":paste ignored.luau",b":end"),
                               (b":paste "+b"a"*300,b":cancel")):
                send(s,header+b"\nreturn 9031\n"+end+b"\n")
                refused=s.wait(b"...> ")
                outcome=b"paste cancelled" if end==b":cancel" else b"paste rejected; no draft created"
                require(b"paste: unfinished expression" in refused and outcome in refused and
                        b"9031" not in refused and PROMPT not in refused,
                        "paste escaped the continuation or evaluated its body")
            require(s.command("2",PROMPT)==b"3\r\n"+PROMPT,
                    "refused paste changed the unfinished expression")

            s.command(":paste cancelled.luau",PASTE)
            send(s,b"staged_variable = 4\r\n:cancel\r\n")
            exact(s,b"paste cancelled\r\n"+PROMPT)
            require(s.command("staged_variable",PROMPT)==b"nil\r\n"+PROMPT,"paste evaluated source")
            s.command(":paste game.luau",PASTE)
            send(s,b"\r\n".join(b":"+v if v==b":end" else v for v in lines)+b"\r\n:end\r\n")
            exact(s,b"paste sealed; :quit then commit to publish\r\n"+PROMPT)
            require(current(disk)[0] == 1, "paste published without commit")
            s.command(":quit",TOP,b"DRAFT_READY")
            s.command("commit",TOP,b"PUBLISHED generation=0002")
        gen,index=current(disk)
        require(gen==2 and "/work/cancelled.luau" not in index, "cancelled paste published")
        dest=root/"copy"
        with disk.open("rb") as f:
            export(f,index["/work/game.luau"],dest)
        require(dest.read_bytes()==expected,"pasted source bytes differ (after CRLF and escape normalization)")
        with boot(args,code,variables,root/"cold",disk,sector,f"console-{sector}-cold") as s:
            s.command("echo off",TOP,b"console echo off")
            s.command("eid",PROMPT,READY)
            require(s.command(":run game.luau",PROMPT)==b"5\t629\r\n"+PROMPT,"cold run differs")
            s.command(":paste rejected.luau",PASTE)
            send(s,b"a"*4096+b"\nprint(646464)\n:end\n")
            rejected=s.wait(PROMPT)
            require(b"paste rejected; no draft created" in rejected and b"646464" not in rejected,
                    "overflow did not drain to paste terminator")
            s.command(":paste too-big.luau",PASTE)
            send(s,b"\n".join(b":"+v if v==b":end" else v for v in lines)+
                 b"\nprint(717171)\n:end\n")
            rejected=s.wait(PROMPT)
            require(b"exceeds 64 KiB" in rejected and b"paste rejected" in rejected and
                    b"717171" not in rejected,"aggregate overflow executed or truncated")
            s.command(":quit",TOP)
            s.command("commit",TOP,b"NOT_PUBLISHED")
        require(current(disk)[0]==2,"failed paste changed published generation")
        print(f"Native console {sector}: exact echo/edit, overflow/byte refusal, silent mode, paste/cancel, "
              f"{len(expected)} bytes persisted and executed after cold boot PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    args=p.parse_args()
    args.echo=True
    args.selector="guest-native-source"
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(exercise,args,code,variables,w) for w in (512,4096)]:
            job.result()


if __name__ == "__main__":
    main()
