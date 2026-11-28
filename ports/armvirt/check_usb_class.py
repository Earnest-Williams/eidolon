"""Boot the class driver builder, inject synthetic HID events and check raw media."""
import argparse
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time

from check import query
from check_drivers import hash64, DONE

BAR_BASE=0x4010000000


def run(args,name,*,logical=512,storage=True,readonly=True,ehci_speed=False,
        keyboard=True,mouse=False,tablet=False,active=True,inject=True,fault=False):
    dest=args.out/name
    dest.mkdir(parents=True,exist_ok=True)
    serial=dest/"serial.log"
    serial.write_bytes(b"")
    disk=dest/"disk.img"
    payload=hashlib.shake_256(name.encode()).digest(256*1024)
    disk.write_bytes(payload)
    cmd=[args.qemu,"-machine","virt-10.0,gic-version=3","-cpu","cortex-a57","-m","128",
         "-nodefaults","-display","none","-monitor","none","-nic","none",
         "-kernel",str(args.image),"-serial","file:"+str(serial),"-qmp","stdio",
         "-append","eidolon.drivers=on"+(" eidolon.usb=on" if active else ""),
         "-device","qemu-xhci,id=x,addr=4,p2=4,p3="+("0" if ehci_speed else "4")]
    if storage:
        image=str(disk)
        if fault:
            rules=dest/"blkdebug.conf"
            rules.write_text('[inject-error]\nevent = "read_aio"\nerrno = "5"\n')
            image=f"blkdebug:{rules}:{image}"
        cmd+=["-drive",f"if=none,id=d,file={image},format=raw,readonly={'on' if readonly else 'off'}",
              "-device",f"usb-storage,bus=x.0,port=1,drive=d,logical_block_size={logical},"
                        f"physical_block_size={logical},rerror=report"]
    if keyboard: cmd+=["-device","usb-kbd,bus=x.0,port=2"]
    if mouse: cmd+=["-device","usb-mouse,bus=x.0,port=3"]
    if tablet: cmd+=["-device","usb-tablet,bus=x.0,port=4"]
    (dest/"command.json").write_text(json.dumps(cmd,indent=2)+"\n")
    fed=set()
    def handle(call,_):
        deadline=time.monotonic()+8
        while time.monotonic()<deadline:
            raw=serial.read_bytes()
            if raw.endswith(DONE): return raw.decode()
            if active and inject:
                for line in raw.split(b"\n")[:-1]:
                    if not line.startswith(b"C-ready "): continue
                    _,_,p,k=line.split()
                    key=int(k,16)
                    if key in fed: continue
                    if key==1:
                        call("send-key",{"keys":[{"type":"qcode","data":"a"}],"hold-time":220})
                    elif key==2:
                        call("input-send-event",{"events":[
                            {"type":"rel","data":{"axis":"x","value":9}},
                            {"type":"rel","data":{"axis":"y","value":-5}},
                        ]})
                    else: raise RuntimeError(f"unexpected HID kind: {key}")
                    fed.add(key)
            time.sleep(0.003)
        raise TimeoutError((name,raw[-3000:]))
    with (dest/"stderr.log").open("wb") as err, subprocess.Popen(
           cmd,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=err,bufsize=0) as proc:
        try:
            _,log=query(proc,[],handle)
        finally:
            if proc.poll() is None: proc.terminate()
            try: proc.wait(timeout=3)
            except subprocess.TimeoutExpired: proc.kill(); proc.wait()
    assert disk.read_bytes()==payload, "USB class trial altered disk"
    disk.unlink()
    records=defaultdict(lambda:defaultdict(list))
    for line in log.splitlines():
        tag,*fields=line.split()
        if not tag.startswith("C-"): continue
        addr,port,*data=map(lambda s:int(s,16),fields)
        assert addr==BAR_BASE+4*0x8000
        records[port][tag].append(data)
    if not active:
        assert not records and not fed
    else:
        base=0 if ehci_speed else 4
        disk_port=1
        assert set(records)==({disk_port} if storage else set())|({base+2} if keyboard else set())|\
                            ({base+3} if mouse else set())|({base+4} if tablet else set())
        if storage:
            r=records[disk_port]
            build,=r["C-build"]
            assert build[:4]==[3,1,0,0x81] and build[-5:]==[4,1,5,6,7]
            assert build[4:10]==([512,0,0,2,512,0] if ehci_speed else [1024,0,15,2,1024,15])
            if logical>4096:
                assert r["C-fail"]==[[2]] and "C-read" not in r
            elif fault:
                assert r["C-fail"]==[[3]] and "C-read" not in r
            else:
                last=len(payload)//logical-1
                assert r["C-media"]==[[last,logical]]
                assert r["C-read"]==[[0,logical,hash64(payload[:logical])],
                                    [last,logical,hash64(payload[-logical:])]]
                assert r["C-pass"]==[[3]] and "C-fail" not in r
        if keyboard:
            r=records[base+2]
            assert r["C-build"][0][0]==1 and r["C-build"][0][-5:]==[4,1,2,3,4]
            assert r["C-ready"]==[[1]]
            if inject:
                assert r["C-report"]==[[1,0,0,4,0,0,0,0,0]] and r["C-pass"]==[[1]], (name,r)
            else:
                assert r["C-no-input"]==[[]] and "C-pass" not in r
        if mouse:
            r=records[base+3]
            assert r["C-build"][0][0]==2 and r["C-build"][0][-5:]==[3,3,1,2,4]
            assert r["C-ready"]==[[2]]
            assert r["C-report"]==[[2,0,9,251]] and r["C-pass"]==[[2]], (name,r)
        if tablet:
            assert records[base+4]=={"C-unbound":[[]]}
    print(f"{name}: PASS")
    return records


def main():
    ap=argparse.ArgumentParser()
    ap.add_argument("--image",required=True,type=Path)
    ap.add_argument("--out",required=True,type=Path)
    ap.add_argument("--qemu",default=os.environ.get("QEMU_ARMVIRT","qemu-system-aarch64"))
    args=ap.parse_args()
    args.image=args.image.resolve()
    args.out=args.out.resolve()
    profiles={
        "three-drivers":dict(mouse=True,tablet=True),
        "usb2-4k":dict(ehci_speed=True,logical=4096,readonly=False),
        "superspeed-4k":dict(logical=4096,keyboard=False),
        "geometry-rejected":dict(logical=8192),
        "storage-error":dict(fault=True),
        "hid-no-event":dict(storage=False,inject=False),
        "enumerate-only":dict(mouse=True,tablet=True,active=False),
    }
    results={name:run(args,name,**p) for name,p in profiles.items()}
    sha=hashlib.sha256(args.image.read_bytes()).hexdigest()
    (args.out/"summary.json").write_text(json.dumps({"sha256":sha,"profiles":results},indent=2)+"\n")
    print(f"{len(profiles)} USB driver build/I/O scenarios: {sha}")


if __name__=="__main__":
    main()
