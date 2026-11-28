"""Exercise identical VirtIO programs on two transports and inventory real USB children."""
import argparse
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time

from check import query, flatten_pci
from check_drivers import hash64, DONE

MMIO = 0x0A000000
HIGH = 0x4010000000
LOW = 0x3F000000


def wait_file(path):
    until = time.monotonic()+8
    while time.monotonic()<until:
        raw = path.read_bytes()
        if raw.endswith(DONE):
            return raw.decode()
        time.sleep(0.01)
    raise TimeoutError(raw[-3000:])


def run(args, name, *, usb=(), pci=True, mmio=False, opt=True, low=False, iommu=False):
    dest = args.out/name
    dest.mkdir(parents=True, exist_ok=True)
    serial = dest/"serial.log"
    serial.write_bytes(b"")
    backing = dest/"disk.img"
    payload = hashlib.shake_256(b"eidolon M31 disk").digest(65536)
    backing.write_bytes(payload)
    machine = "virt-10.0,gic-version=3"
    if low: machine += ",highmem=off"
    if iommu: machine += ",iommu=smmuv3"
    ecam = LOW if low else HIGH
    cmd = [args.qemu, "-machine", machine, "-cpu", "cortex-a57", "-accel", "tcg", "-m", "128",
           "-nodefaults", "-display", "none", "-monitor", "none", "-nic", "none",
           "-kernel", str(args.image), "-serial", f"file:{serial}", "-qmp", "stdio",
           "-global", "virtio-mmio.force-legacy=off"]
    if opt: cmd += ["-append", "eidolon.drivers=on"]
    expected_usb = {}
    disk_args = ",logical_block_size=4096,physical_block_size=4096,queue-size=16"
    if pci:
        cmd += ["-drive", f"if=none,id=vbp,file={backing},format=raw,readonly=on",
                "-device", "virtio-blk-pci,addr=7,disable-legacy=on,drive=vbp"+disk_args,
                "-object", "rng-random,id=vrp,filename=/dev/zero",
                "-device", "virtio-rng-pci,addr=5,disable-legacy=on,rng=vrp"]
    if mmio:
        cmd += ["-drive", f"if=none,id=vbm,file={backing},format=raw,readonly=on",
                "-device", "virtio-blk-device,bus=virtio-mmio-bus.20,drive=vbm"+disk_args,
                "-object", "rng-random,id=vrm,filename=/dev/zero",
                "-device", "virtio-rng-device,bus=virtio-mmio-bus.8,rng=vrm"]
    for dev, ports, guests in usb:
        u2,u3=ports
        host = ecam + dev*0x8000
        cmd += ["-device", f"qemu-xhci,id=host{dev},addr={dev:x},p2={u2},p3={u3}"]
        entries = expected_usb[host] = {}
        for plug, kind in guests:
            extra=[]
            if kind=="kbd":
                speed,vid,pid,klass=3,0x627,1,[3,1,1]
            elif kind=="tablet":
                speed,vid,pid,klass=3,0x627,1,[3,0,0]
            elif kind=="mouse":
                speed,vid,pid,klass=3,0x627,1,[3,1,2]
            elif kind=="storage":
                tag=f"ud{dev}{plug}"
                cmd += ["-drive", f"if=none,id={tag},file={backing},format=raw,readonly=on"]
                extra=[f"drive={tag}"]
                speed,vid,pid,klass=4,0x46F4,1,[8,6,0x50]
            elif kind=="audio":
                tag=f"snd{dev}{plug}"
                cmd += ["-audiodev", f"none,id={tag}"]
                extra=[f"audiodev={tag}", "multi=on"]
                speed,vid,pid,klass=1,0x46F4,2,[[1,1,0]]+[[1,2,0]]*4
            else:
                raise ValueError(kind)
            # The controller numbers SuperSpeed roots before USB2 companion roots.
            port=plug if speed==4 else u3+plug
            entries[port]=(speed,vid,pid,klass if kind=="audio" else [klass])
            cmd += ["-device", ",".join([f"usb-{kind}", f"bus=host{dev}.0", f"port={plug}"]+extra)]
    (dest/"command.json").write_text(json.dumps(cmd,indent=2)+"\n")
    done = {}
    def extra(call,facts):
        done["serial"]=wait_file(serial)
        found=flatten_pci(facts[0])
        command, bars = {}, {}
        for key in found:
            bus,slot,fn=map(lambda p:int(p,16),re.split(r"[:.]",key))
            addr=ecam+(bus<<20)+(slot<<15)+(fn<<12)
            def read(off,count):
                reply=call("human-monitor-command",{"command-line":f"xp /{count}wx {addr+off:#x}"})
                values=[]
                for line in reply.splitlines():
                    values.extend(re.findall(r"0x([0-9a-fA-F]{8})\b",line.partition(":")[2]))
                return [int(x,16) for x in values]
            command[key]=read(4,1)[0]&0xffff
            bars[key]=read(0x10,6)
        return {"command":command,"bars":bars,
                "usb":call("human-monitor-command",{"command-line":"info usb"})}
    with (dest/"stderr.log").open("wb") as err, subprocess.Popen(
          cmd,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=err,bufsize=0) as proc:
        try:
            facts,after=query(proc,[("query-pci",)],extra)
        finally:
            if proc.poll() is None: proc.terminate()
            try: proc.wait(timeout=3)
            except subprocess.TimeoutExpired: proc.kill(); proc.wait()
    (dest/"oracle.json").write_text(json.dumps(dict(pci=facts[0],**after),indent=2)+"\n")
    assert backing.read_bytes()==payload, "a peripheral changed its backing media"
    backing.unlink()
    records=defaultdict(lambda:defaultdict(list))
    for line in done["serial"].splitlines():
        tag,*fields = line.split()
        if tag.startswith(("B-","D-","U-")):
            key,*row=map(lambda p:int(p,16),fields)
            records[key][tag].append(row)
    found=flatten_pci(facts[0])
    for key in found:
        if key=="00:00.0": continue
        assert not after["command"][key]&0x407, (name,"PCI command not restored",key,after)
        for b in after["bars"][key]:
            assert b<16, (name,"PCI BAR not restored",key,after)
    if not opt or iommu:
        assert not records, (name,records)
    else:
        want={}
        if pci: want.update({ecam+7*0x8000:2,ecam+5*0x8000:4})
        if mmio: want.update({MMIO+20*0x200:2,MMIO+8*0x200:4})
        assert set(records)==set(want)|set(expected_usb), (name,records)
        for a,kind in want.items():
            r=records[a]
            assert r["D-plan"][0][0]==kind and r["D-pass"]==[[]]
            assert "D-fail" not in r and "D-skip" not in r
            data=r["D-io"]
            if a>=ecam:
                assert r["D-pci"][0][0]==kind and r["B-bar"]
                bdf=f"00:{(a-ecam)//0x8000:02x}.0"
                assert found[bdf][:2]==(0x1af4,0x1040+kind), (name,bdf,found)
            if kind==2:
                assert data==[[0,4096,hash64(payload[:4096])],[120,4096,hash64(payload[-4096:])]]
            else: assert data==[[0,32,0]]
        if mmio and pci:
            # Match the verified bytecode, not transport-specific feature words.
            for pci_key,mmio_key in ((ecam+7*0x8000,MMIO+20*0x200),(ecam+5*0x8000,MMIO+8*0x200)):
                assert records[pci_key]["D-plan"][0][9:]==records[mmio_key]["D-plan"][0][9:]
        for host, children in expected_usb.items():
            rec=records[host]
            assert rec["U-done"]==[[len(children),0]]
            assert "U-quarantine" not in rec and "U-port-fail" not in rec
            assert {p for p,status in rec["U-port"] if status&1}==children.keys()
            assert {p:tuple(x[:3]) for p,*x in rec["U-device"]}=={p:v[:3] for p,v in children.items()}
            interfaces=defaultdict(list)
            for p,*r in rec["U-interface"]: interfaces[p].append(r[-3:])
            assert interfaces=={p:v[3] for p,v in children.items()}
            assert {p for p,*r in rec["U-config"]}==children.keys()
            for p, (speed,*_) in children.items():
                ep=[r[3:] for port,*r in rec["U-endpoint"] if port==p]
                if speed==4:
                    assert sorted((row[0],row[1]&3,row[2]) for row in ep)==[(2,2,1024),(129,2,1024)]
                    assert len([r for r in rec["U-ss-companion"] if r[0]==p])==2
                elif speed==1:
                    assert len(ep)==3 and [row[2] for row in ep]==[192,576,768]
                    assert all(row[0]==1 and row[1]&3==1 for row in ep)
                else:
                    assert len(ep)==1 and ep[0][0:2]==[129,3]
        mbps={1:12,2:1,3:480,4:5000}
        speeds=sorted(int(x) for x in re.findall(r"Speed (\d+) Mb/s",after["usb"]))
        assert speeds==sorted(mbps[v[0]] for hosts in expected_usb.values() for v in hosts.values()), after["usb"]
    print(f"{name}: PASS")
    return {f"{k:x}":r for k,r in records.items()}


def main():
    ap=argparse.ArgumentParser()
    ap.add_argument("--image",required=True,type=Path)
    ap.add_argument("--out",required=True,type=Path)
    ap.add_argument("--qemu",default=os.environ.get("QEMU_ARMVIRT","qemu-system-aarch64"))
    args=ap.parse_args()
    args.out=args.out.resolve()
    args.image=args.image.resolve()
    rich=[(4,(4,4),[(1,"storage"),(2,"kbd"),(3,"tablet")])]
    profiles={
        "all-buses":dict(usb=rich,mmio=True),
        "low-ecam":dict(usb=[(3,(2,2),[(2,"mouse")])],low=True),
        "two-controllers":dict(usb=[(4,(2,2),[(1,"kbd")]),(8,(4,4),[(3,"storage")])],pci=False),
        "full-speed-audio":dict(usb=[(3,(4,4),[(2,"audio")])],pci=False),
        "empty-controller":dict(usb=[(4,(4,4),[])],pci=False),
        "policy-off":dict(usb=rich,opt=False),
        "iommu-refusal":dict(usb=rich,iommu=True),
    }
    out={n:run(args,n,**p) for n,p in profiles.items()}
    version=hashlib.sha256(args.image.read_bytes()).hexdigest()
    (args.out/"summary.json").write_text(json.dumps({"sha256":version,"profiles":out},indent=2)+"\n")
    print(f"{len(profiles)} PCI/USB profiles verified with image {version}")


if __name__=="__main__":
    main()
