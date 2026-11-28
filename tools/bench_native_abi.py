#!/usr/bin/env python3
"""Compare the reference and optimized native ABI under the same QEMU setup."""
import argparse
import os
from pathlib import Path
from statistics import median
import struct
import tempfile
from time import perf_counter_ns

from check_boot import firmware
from check_guest_worker import TOP, boot
from check_guest_native_abi import PROMPT, READY
from check_trial import require
from mkefs import build_image


def sample(args, build, tag, sector, round_, code, variables):
    args.build_dir=build
    with tempfile.TemporaryDirectory(prefix="eid54-bench-") as tmp:
        root=Path(tmp)
        disk=root/"state.raw"
        disk.write_bytes(build_image(160,{"/work/ready":b"ready"}))
        launch, maps=[],[]
        with boot(args,code,variables,root/"bench",disk,sector,
                  f"m54-bench-{tag}-{sector}-{round_}") as s:
            for _ in range(6):
                start=perf_counter_ns()
                s.command("eid",PROMPT,READY)
                launch.append((perf_counter_ns()-start)/1e6)
                start=perf_counter_ns()
                s.command("budget-probe",PROMPT,b"map budget exhausted as expected")
                maps.append((perf_counter_ns()-start)/1e6)
                s.command("exit",TOP,b"no sealed draft")
    return launch,maps


def page_input(elf):
    off=struct.unpack_from("<Q",elf,32)[0]
    count=struct.unpack_from("<H",elf,56)[0]
    files,mapped=0,0
    for i in range(count):
        kind,_,_,addr,_,length,mem,_=struct.unpack_from("<II6Q",elf,off+i*56)
        if kind==1:
            mapped+=((addr+mem+4095)&~4095)-(addr&~4095)
            files+=length
    return files,mapped


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--reference",type=Path,required=True)
    p.add_argument("--optimized",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    args=p.parse_args()
    args.selector="guest-native-abi"
    r=(args.reference/"guest/native-user.elf").read_bytes()
    o=(args.optimized/"guest/native-user.elf").read_bytes()
    require(r==o,"benchmark needs the exact same guest binary")
    files,mapped=page_input(o)
    print(f"ELF work per start: old clear=4194304 B; new clear={mapped-files} B; "
          f"file copy={files} B in both; mapped image={mapped} B",flush=True)
    print("Wall time includes the console round trip; OVMF boots are excluded. QEMU TCG, not hardware.",flush=True)
    code,variables=firmware()
    for sector in (512,4096):
        pair=[("reference",args.reference),("optimized",args.optimized)]
        out={name:([],[]) for name,_ in pair}
        for i in range(2):
            for name,build in (pair if i%2==0 else reversed(pair)):
                got=sample(args,build,name,sector,i,code,variables)
                for acc,data in zip(out[name],got):
                    acc.extend(data)
        for index,label in enumerate(("session launch","40 MiB map/unmap")):
            before,after=(out[x][index] for x in ("reference","optimized"))
            print(f"{sector} B | {label} | n={len(before)} per variant | reference "
                  f"{median(before):.3f} ms [{min(before):.3f}, {max(before):.3f}] | optimized "
                  f"{median(after):.3f} ms [{min(after):.3f}, {max(after):.3f}]",flush=True)


if __name__=="__main__":
    main()
