"""Compare a live Eidolon ARM survey with libfdt, QMP, and the run manifest."""
import argparse
import re
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import random
from select import select
import subprocess
import tempfile
import time

ENTROPY = {("/chosen", "rng-seed"), ("/chosen", "kaslr-seed")}


def parse_fdt(path):
    lib=C.CDLL(os.environ.get("LIBFDT","libfdt.so.1"))
    calls={
        "fdt_check_full":([C.c_void_p,C.c_size_t],C.c_int),
        "fdt_num_mem_rsv":([C.c_void_p],C.c_int),
        "fdt_get_mem_rsv":([C.c_void_p,C.c_int,C.POINTER(C.c_uint64),C.POINTER(C.c_uint64)],C.c_int),
        "fdt_next_node":([C.c_void_p,C.c_int,C.POINTER(C.c_int)],C.c_int),
        "fdt_get_name":([C.c_void_p,C.c_int,C.POINTER(C.c_int)],C.c_char_p),
        "fdt_first_property_offset":([C.c_void_p,C.c_int],C.c_int),
        "fdt_next_property_offset":([C.c_void_p,C.c_int],C.c_int),
        "fdt_getprop_by_offset":([C.c_void_p,C.c_int,C.POINTER(C.c_char_p),C.POINTER(C.c_int)],C.c_void_p),
    }
    for name,(args,ret) in calls.items():
        func=getattr(lib,name); func.argtypes=args; func.restype=ret
    raw=path.read_bytes()
    blob=C.create_string_buffer(raw)
    assert lib.fdt_check_full(blob,len(raw))==0, "host libfdt rejected QEMU DTB"
    nodes={}
    depth=C.c_int(-1); offset=-1; stack=[]
    while True:
        offset=lib.fdt_next_node(blob,offset,C.byref(depth))
        if offset<0 or depth.value<0: break
        name=lib.fdt_get_name(blob,offset,None).decode()
        stack=stack[:depth.value]+[name]
        full="/"+"/".join(stack[1:])
        assert full not in nodes
        props=nodes[full]={}
        prop=lib.fdt_first_property_offset(blob,offset)
        while prop>=0:
            name=C.c_char_p(); size=C.c_int()
            data=lib.fdt_getprop_by_offset(blob,prop,C.byref(name),C.byref(size))
            assert data and size.value>=0
            n=name.value.decode()
            props[n]=(size.value,None if (full,n) in ENTROPY else C.string_at(data,size.value))
            prop=lib.fdt_next_property_offset(blob,prop)
    reservations=[]
    for i in range(lib.fdt_num_mem_rsv(blob)):
        a=C.c_uint64(); n=C.c_uint64()
        assert lib.fdt_get_mem_rsv(blob,i,C.byref(a),C.byref(n))==0
        reservations.append((a.value,n.value))
    return nodes,reservations


def parse_guest(text):
    nodes={}; stack=[]; vars={}; features={}; virt={}; pci={}; words={}; caps={}; gic={}; rsv=[]
    assert text.startswith("EIDOLON_ARMVIRT survey-v1\n") and text.endswith("EIDOLON_ARMVIRT done\n")
    for line in text.splitlines()[1:-1]:
        tag,_,tail=line.partition(" ")
        if tag=="N":
            stack.append(tail); path="/"+"/".join(stack[1:])
            assert path not in nodes
            nodes[path]={}
        elif tag=="E": stack.pop()
        elif tag=="P":
            n,size,h=tail.split(" ")
            size=int(size,16)
            data=None if h=="-" else bytes.fromhex(h)
            assert data is None or len(data)==size
            assert n not in nodes[path]
            nodes[path][n]=(size,data)
        elif tag in ("C","F"):
            n,x=tail.split()
            group=vars if tag=="C" else features
            assert n not in group
            group[n]=int(x,16)
        elif tag in ("V","I"):
            key,*nums=tail.split()
            group=virt if tag=="V" else pci
            assert key not in group
            group[key]=tuple(int(x,16) for x in nums)
        elif tag=="R": rsv.append(tuple(int(x,16) for x in tail.split()))
        elif tag=="G":
            addr,kind,vendor=tail.split()
            assert addr not in gic
            gic[addr]=(int(kind,16),int(vendor,16))
        elif tag=="W":
            addr,word=tail.split()
            assert addr not in words
            words[addr]=int(word,16)
        elif tag=="A":
            addr,offset,id,raw=tail.split()
            assert (addr,offset) not in caps
            caps[addr,offset]=(int(id,16),int(raw,16))
        else: raise ValueError(f"unexpected guest line: {line}")
        if tag=="E": path="/"+"/".join(stack[1:])
    assert not stack
    return nodes,vars,features,virt,pci,words,caps,gic,rsv


def query(proc,commands,follow):
    buf=bytearray()
    def receive(deadline):
        while b"\n" not in buf:
            left=deadline-time.monotonic()
            if left<=0 or not select([proc.stdout],[],[],left)[0]:
                raise TimeoutError("QMP timeout")
            data=os.read(proc.stdout.fileno(),65536)
            if not data: raise RuntimeError("QMP closed")
            buf.extend(data)
        i=buf.index(b"\n")
        row=bytes(buf[:i]); del buf[:i+1]
        return json.loads(row)
    assert "QMP" in receive(time.monotonic()+8)
    def call(name,args=None):
        msg={"execute":name,"id":name}
        if args is not None: msg["arguments"]=args
        proc.stdin.write(json.dumps(msg).encode()+b"\n")
        proc.stdin.flush()
        deadline=time.monotonic()+5
        while True:
            r=receive(deadline)
            if r.get("id")==name:
                if "error" in r: raise RuntimeError(r)
                return r["return"]
    call("qmp_capabilities")
    facts=[call(*c) for c in commands]
    return facts,follow(call,facts)


def flatten_pci(qmp):
    found={}
    def step(devices):
        for d in devices:
            a=f"{d['bus']:02x}:{d['slot']:02x}.{d['function']:x}"
            i=d["id"]
            found[a]=(i["vendor"],i["device"],d["class_info"]["class"])
            if "pci_bridge" in d:
                step(d["pci_bridge"].get("devices",[]))
    for bus in qmp: step(bus["devices"])
    return found


def capture(profile, args, td, disk):
    name,cpu,gic,cores,ram,legacy,mmio,devices=profile
    dest=args.out/name
    dest.mkdir(parents=True,exist_ok=True)
    m=f"virt-10.0,gic-version={gic}"
    cmd=[args.qemu,"-machine",m,"-cpu",cpu,"-accel","tcg","-m",str(ram),"-smp",str(cores),
         "-nodefaults","-display","none","-monitor","none","-serial","stdio",
         "-kernel",str(args.image),"-global",f"virtio-mmio.force-legacy={'on' if legacy else 'off'}"]
    ids={}
    for slot,kind in mmio.items():
        bus=f"bus=virtio-mmio-bus.{slot}"
        if kind=="rng":
            cmd+=["-device",f"virtio-rng-device,{bus}"]
        elif kind=="blk":
            cmd+=["-drive",f"if=none,id=b{slot},file={disk},format=raw,readonly=on",
                  "-device",f"virtio-blk-device,drive=b{slot},{bus}"]
        elif kind=="net":
            cmd+=["-netdev",f"hubport,id=n{slot},hubid=0","-device",f"virtio-net-device,netdev=n{slot},{bus}"]
        ids[slot]={"net":1,"blk":2,"rng":4}[kind]
    for dev in devices:
        if dev=="nvme":
            cmd+=["-drive",f"if=none,id=nv,file={disk},format=raw,readonly=on",
                  "-device","nvme,drive=nv,serial=eidolon-survey"]
        elif dev=="xhci":
            cmd+=["-device","qemu-xhci"]
        elif dev=="rng-pci":
            cmd+=["-device","virtio-rng-pci"]
    if "net" not in mmio.values(): cmd+=["-nic","none"]
    dump=list(cmd); dump[2]=m+",dumpdtb="+str(dest/"board.dtb")
    subprocess.run(dump,check=True,capture_output=True,timeout=12)
    host,host_rsv=parse_fdt(dest/"board.dtb")
    def extra(call,facts):
        item=[p["reg"][1] for p in host.values()
              if p.get("compatible",(0,b""))[1] and b"pci-host-ecam-generic\0" in p["compatible"][1]]
        assert len(item)==1
        base=int.from_bytes(item[0][:8],"big")
        def words(start,n):
            raw=call("human-monitor-command",{"command-line":f"xp /{n}wx {start:#x}"})
            vals=[]
            for line in raw.splitlines():
                _,sep,row=line.partition(":")
                if sep: vals.extend(re.findall(r"0x([0-9a-fA-F]{8})\b",row))
            assert len(vals)==n,(hex(start),raw[:200],len(vals))
            return [int(x,16) for x in vals]
        cfg={}
        for bdf in flatten_pci(facts[2]):
            b,d,f=(int(x,16) for x in re.split(r"[:.]",bdf))
            start=base+(b<<20)+(d<<15)+(f<<12)
            cfg[bdf]=words(start,1024)
        intc=[p["reg"][1] for p in host.values() if
              p.get("compatible",(0,b""))[1] and
              any(c in p["compatible"][1] for c in (b"arm,gic-v3\0",b"arm,cortex-a15-gic\0"))]
        assert len(intc)==1
        gic_base=int.from_bytes(intc[0][:8],"big")
        return cfg,f"{gic_base:016x}"
    run=list(cmd); run[run.index("-serial")+1]="file:"+str(dest/"serial.log")
    with (dest/"stderr.log").open("wb") as err, subprocess.Popen(
            run+["-qmp","stdio"],stdin=subprocess.PIPE,stdout=subprocess.PIPE,
            stderr=err,bufsize=0) as proc:
        try:
            model,*overrides=cpu.split(",")
            props={k:v=="on" for k,v in (x.split("=") for x in overrides) if k!="sme"}
            req=[("query-cpus-fast",),("query-memory-size-summary",),("query-pci",),
                 ("query-cpu-model-expansion",{"type":"full","model":{"name":model,"props":props}}),
                 ("human-monitor-command",{"command-line":"info qtree"})]
            facts,(config,host_gic)=query(proc,req,extra)
            until=time.monotonic()+8
            while time.monotonic()<until:
                text=(dest/"serial.log").read_text()
                if text.endswith("EIDOLON_ARMVIRT done\n"): break
                if proc.poll() is not None: break
                time.sleep(0.04)
        finally:
            if proc.poll() is None: proc.terminate()
            try: proc.wait(timeout=3)
            except subprocess.TimeoutExpired: proc.kill(); proc.wait()
    (dest/"qmp.json").write_text(json.dumps(facts[:4],indent=2)+"\n")
    (dest/"qtree.txt").write_text(facts[4])
    guest,registers,features,virt,pci,words,caps,gic_info,rsv=parse_guest(text)
    assert rsv==host_rsv,(name,"reserve map")
    assert guest==host, (name,"DT inventory differs",set(guest)^set(host),
                         [p for p in host if host[p]!=guest.get(p)])
    cpu_count=sum(path.startswith("/cpus/cpu@") and "device_type" in props for path,props in guest.items())
    ram_bytes=sum(int.from_bytes(props["reg"][1][8:16],"big") for p,props in guest.items()
                  if p.startswith("/memory@"))
    assert cpu_count==len(facts[0])==cores, (name,"CPU count")
    assert ram_bytes==facts[1]["base-memory"]==ram*1048576, (name,"RAM")
    cfg_buses={k:(v[0],v[1],v[2]>>16) for k,v in pci.items()}
    host_buses=flatten_pci(facts[2])
    assert cfg_buses==host_buses,(name,"PCI",cfg_buses,host_buses)
    knowncaps={}
    for addr,c in config.items():
        v,d,cl=host_buses[addr]
        assert c[0]==(d<<16)|v and c[2]>>16==cl
        assert pci[addr][2:]==(c[2],(c[3]>>16)&255)
        if ((c[3]>>16)&127)>1 or not c[1]&(1<<20): continue
        off=c[0x34//4]&0xff; seen=set(); pcie=False
        while 0x40<=off<=0xfc and off%4==0 and off not in seen:
            seen.add(off); h=c[off//4]; ident=h&0xff
            if not ident or ident==255: break
            knowncaps[addr,f"{off:03x}"]=(ident,h&0xffff)
            pcie |= ident==0x10
            off=(h>>8)&255
        if not pcie: continue
        off=0x100
        while 0x100<=off<=0xffc and off%4==0:
            h=c[off//4]; ident=h&0xffff
            if ident in (0,0xffff): break
            knowncaps[addr,f"{off:03x}"]=(ident,h)
            next_off=h>>20
            if next_off<=off: break
            off=next_off
    assert knowncaps==caps,(name,"PCI capabilities",knowncaps,caps)
    window_addrs=sorted(int.from_bytes(props["reg"][1][:8],"big") for props in guest.values()
                        if props.get("compatible",(0,b""))[1] and b"virtio,mmio\0" in props["compatible"][1])
    assert len(window_addrs)==len(virt)==32
    assert {int(x,16) for x in virt}==set(window_addrs)
    not_legacy=not legacy
    for slot,addr in enumerate(window_addrs):
        magic,version,id,vendor=virt[f"{addr:016x}"]
        assert magic==0x74726976 and version==(1 if legacy else 2) and id==ids.get(slot,0), (
            name,"VirtIO slot",slot,hex(addr),id,ids.get(slot,0))
        assert vendor==0x554d4551
        if id:
            word=words[f"{addr:016x}"]
            assert bool(word&(1<<32))==not_legacy
            if id==2: assert word&(1<<5), (name,"block read-only feature")
            if id==1: assert word&(1<<5), (name,"net MAC feature")
    assert len(words)==len(mmio)
    assert set(gic_info)=={host_gic} and gic_info[host_gic][1]!=0, (name,gic_info,host_gic)
    qtree=facts[4]
    qvirt={(int(slot),int(addr,16)):kind for addr,slot,kind in re.findall(
           r"    mmio ([0-9a-f]+)/[0-9a-f]+\r?\n    bus: virtio-mmio-bus\.(\d+)\r?\n"
           r"      type virtio-mmio-bus\r?\n      dev: virtio-(rng|net|blk)-device,",qtree)}
    assert qvirt=={(slot,window_addrs[slot]):kind for slot,kind in mmio.items()}, (name,qvirt,mmio)
    modelprops=facts[3]["model"]["props"]
    for key in ("sve","sme"):
        if key in modelprops: assert bool(features[key.upper()])==modelprops[key], (name,key,features[key.upper()])
    if "sme=off" in cpu: assert not features["SME"], (name,"SME masked but exposed")
    assert registers["CNTFRQ"]>0 and registers["CURRENTEL"] in (4,8,12)
    assert bool(features["SVE"])==("ZFR0" in registers)
    assert bool(features["SME"])==("SMFR0" in registers)
    assert any((b"arm,gic-v3\0" if gic==3 else b"arm,cortex-a15-gic\0") in props.get("compatible",(0,b""))[1]
               for p,props in guest.items())
    return dict(profile=name,nodes=len(guest),properties=sum(map(len,guest.values())),cores=cores,
                memory_mib=ram,gic=gic,virtio_windows=len(virt),virtio_devices=len(mmio),pci=len(pci),pci_caps=len(caps),
                sve=features["SVE"],sme=features["SME"],midr=f"{registers['MIDR']:08x}")


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--qemu",default=os.environ.get("QEMU_ARM","qemu-system-aarch64"))
    p.add_argument("--image",type=Path,required=True)
    p.add_argument("--out",type=Path,required=True)
    p.add_argument("--variants",type=int,default=32)
    a=p.parse_args()
    a.image=a.image.resolve(); a.out=a.out.resolve(); a.out.mkdir(parents=True,exist_ok=True)
    signature=hashlib.sha256(a.image.read_bytes()).hexdigest()
    profiles=[
        ("rich","max",3,4,768,False,{0:"rng",7:"blk",31:"net"},["nvme","xhci","rng-pci"]),
        ("sparse","cortex-a57",2,1,192,True,{},[]),
        ("sve-off","max,sve=off,sme=off",3,2,256,False,{17:"rng"},["xhci"]),
    ]
    rand=random.Random(0xE1D029)
    for i in range(a.variants):
        mmio={slot:rand.choice(["rng","net","blk"]) for slot in rand.sample(range(32),rand.randrange(5))}
        devices=rand.sample(["nvme","xhci","rng-pci"],rand.randrange(4))
        profiles.append((f"fuzz-{i:02}",rand.choice(["max","cortex-a57","max,sve=off,sme=off"]),
                        rand.choice((2,3)),rand.choice((1,2,4)),rand.choice((128,256,512)),
                        rand.choice((True,False)),mmio,devices))
    report=[]
    with tempfile.TemporaryDirectory(prefix="eid29-") as td:
        td=Path(td); disk=td/"disk.raw"; disk.write_bytes(bytes(65536))
        for profile in profiles:
            row=capture(profile,a,td,disk); report.append(row)
            print("PASS",json.dumps(row,separators=(",",":")),flush=True)
            assert hashlib.sha256(a.image.read_bytes()).hexdigest()==signature
    (a.out/"summary.json").write_text(json.dumps({"image_sha256":signature,"results":report},indent=2)+"\n")
    print(f"PASS: frozen image {signature}; all {len(report)} profiles")


if __name__=="__main__":
    main()
