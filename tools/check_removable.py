"""Boot the same removable seed against two OVMF hardware profiles."""
import argparse
import hashlib
import os
from pathlib import Path
from selectors import DefaultSelector, EVENT_READ
import shutil
import subprocess
import tempfile
from time import monotonic, sleep
from check_boot import firmware
from check_trial import require
from check_txn import crc32c


def boot_device(bus):
    if bus=="usb":
        return ["-device","qemu-xhci,id=usb","-device","usb-storage,drive=boot,bus=usb.0,bootindex=1"]
    if bus=="nvme":
        return ["-device","nvme,drive=boot,serial=eidolon-frozen,bootindex=1"]
    if bus=="sata":
        return ["-device","ide-hd,drive=boot,bus=ide.0,bootindex=1"]
    raise ValueError(f"unrecognized boot transport: {bus}")


def launch(args, firmware_code, firmware_vars, root, name, machine, cpu, bus, corrupt=False):
    session=root/name
    esp=session/"esp"
    shutil.copytree(args.build_dir/"removable",esp)
    source=esp/"EIDOLON.BIN"
    expected=source.read_bytes()
    if corrupt:
        source.write_bytes(expected[:333]+bytes([expected[333]^1])+expected[334:])
    known={p.relative_to(esp):p.read_bytes() for p in esp.rglob("*") if p.is_file()}
    variables=session/"vars.fd"
    shutil.copyfile(firmware_vars, variables)
    device=boot_device(bus)
    cmd=[args.qemu,"-machine",machine,"-cpu",cpu,"-accel","tcg","-m","256","-smp","1",
         "-nodefaults","-display","none","-monitor","none","-nic","none","-serial","stdio",
         "-drive",f"if=pflash,format=raw,unit=0,readonly=on,file={firmware_code}",
         "-drive",f"if=pflash,format=raw,unit=1,file={variables}",
         "-drive",f"if=none,id=boot,format=raw,file=fat:rw:{esp}"]+device
    trace=bytearray()
    commands=((b"EIDOLON_SHELL ready",b"help\r"),(b"hardware facts;",b"check\r"),
              (b"check-count",b"probe\r"),(b"probe-count",b"exit\r"))
    pos=0
    timeout=monotonic()+args.timeout
    with (session/"stderr").open("wb") as err, subprocess.Popen(cmd,stdin=subprocess.PIPE,
                 stdout=subprocess.PIPE,stderr=err,bufsize=0) as proc:
        try:
            with DefaultSelector() as sel:
                sel.register(proc.stdout, EVENT_READ)
                while (remaining:=timeout-monotonic())>0 and sel.select(remaining):
                    data=os.read(proc.stdout.fileno(),4096)
                    if not data: break
                    trace.extend(data)
                    if b"EIDOLON_SHELL exit" in trace or len(trace)>150_000: break
                    if pos >= len(commands): continue
                    marker, send=commands[pos]
                    ready=marker in trace
                    if marker==b"check-count": ready=trace.count(b"EIDOLON_CHECK_")>=2
                    if marker==b"probe-count": ready=trace.count(b"EIDOLON_PROBE cpu=")>=2
                    # Do not inject keystrokes until the prompt has been output.
                    if ready and trace.rstrip().endswith(b"eidolon>"):
                        proc.stdin.write(send); proc.stdin.flush()
                        pos+=1
        finally:
            if proc.poll() is None: proc.terminate()
            try: proc.wait(timeout=4)
            except subprocess.TimeoutExpired:
                proc.kill(); proc.wait()
    evidence=args.build_dir/"serial"; evidence.mkdir(exist_ok=True,parents=True)
    (evidence/f"removable-{name}.log").write_bytes(trace)
    require(pos==4 and b"EIDOLON_SHELL exit" in trace and b"transport="+bus.encode() in trace,
            f"{name}: missing hardware choice or shell result after {pos} commands\n{trace[-6000:]!r}")
    if corrupt:
        require(trace.count(b"EIDOLON_CHECK_FAIL reason=fixture-mismatch")==2 and b"EIDOLON_CHECK_OK" not in trace,
                f"{name}: corrupt data not rejected")
    else:
        choice=b"sse42" if "sse4.2" not in cpu else b"scalar"
        crc=f"{crc32c(expected):08x}".encode()
        sha=hashlib.sha256(expected).hexdigest().encode()
        check=b"EIDOLON_CHECK_OK bytes=00001000 crc32c="+crc+b" impl="+choice
        sha_choice=(b"sha-ni sha-reason=oracle-pass" if "+sha-ni" in cpu else
                    b"scalar sha-reason=capability-unavailable")
        require(trace.count(check)==2 and trace.count(b"sha256="+sha+b" sha-impl="+sha_choice)==2,
                f"{name}: wrong data or checksum choice\n{trace[-4500:]!r}")
    require({p.relative_to(esp):p.read_bytes() for p in esp.rglob("*") if p.is_file()}==known,
            "guest modified the boot files")
    print(f"{name}: {bus} boot, interactive console, "+("changed bytes rejected" if corrupt else "verified "+choice.decode()),
          flush=True)


def native_screen(args, firmware_code, firmware_vars, root, corrupt=False,
                  machine="pc-q35-7.2", cpu="Haswell", bus="sata", shell=False, no_ps=False):
    name=("native-unverified" if corrupt else "native-verified")+("-"+bus if shell else "")
    if no_ps: name += "-acpi-unsupported"
    session=root/name
    esp=session/"esp"
    shutil.copytree(args.build_dir/"removable",esp)
    if corrupt: (esp/"EIDOLON.BIN").unlink()
    boot_files={p.relative_to(esp):p.read_bytes() for p in esp.rglob("*") if p.is_file()}
    variables=session/"vars.fd"
    shutil.copyfile(firmware_vars,variables)
    screen=(session/"screen.ppm").resolve()
    snapshots={n:(session/(n+".ppm")).resolve() for n in ("help", "facts", "park")}
    device=boot_device(bus)
    cmd=[args.qemu,"-machine",machine,"-cpu",cpu,"-accel","tcg","-m","256","-smp","1",
         "-nodefaults","-device","VGA","-display","none","-nic","none","-serial","mon:stdio",
         "-drive",f"if=pflash,format=raw,unit=0,readonly=on,file={firmware_code}",
         "-drive",f"if=pflash,format=raw,unit=1,file={variables}",
         "-drive",f"if=none,id=boot,format=raw,file=fat:rw:{esp}"]+device
    trace=bytearray()
    step=0
    timeout=monotonic()+args.timeout
    with (session/"stderr").open("wb") as err, subprocess.Popen(cmd,stdin=subprocess.PIPE,
                 stdout=subprocess.PIPE,stderr=err,bufsize=0) as proc:
        try:
            with DefaultSelector() as sel:
                sel.register(proc.stdout,EVENT_READ)
                while (left:=timeout-monotonic())>0:
                    if step==3 and screen.exists() and screen.stat().st_size>10000: break
                    for _ in sel.select(min(left,0.1)):
                        data=os.read(proc.stdout.fileno(),4096)
                        if data: trace.extend(data)
                    if proc.poll() is not None: break
                    if step==0 and b"EIDOLON_SHELL ready" in trace and trace.rstrip().endswith(b"eidolon>"):
                        proc.stdin.write(b"native\r"); step=1
                    if step==1 and b"screen proof, reset to return" in trace:
                        proc.stdin.write(b"\x01c"); step=2
                    if step==2 and b"(qemu)" in trace:
                        # Delay until the actual CPU paints the framebuffer.
                        sleep(1)
                        proc.stdin.write(("screendump "+str(screen)+"\n").encode()); step=3
            if shell and step==3 and proc.poll() is None:
                for word in snapshots:
                    for key in (*word,"ret"):
                        proc.stdin.write(f"sendkey {key} 40\n".encode())
                        sleep(0.15)
                    proc.stdin.write(f"screendump {snapshots[word]}\n".encode())
                    sleep(0.35)
                    # Keep the shared serial/monitor pipe from filling.
                    with DefaultSelector() as monitor_out:
                        monitor_out.register(proc.stdout,EVENT_READ)
                        for _ in range(16):
                            if not monitor_out.select(0): break
                            data=os.read(proc.stdout.fileno(),4096)
                            if not data: break
                            trace.extend(data)
        finally:
            if proc.poll() is None: proc.terminate()
            try: proc.wait(timeout=4)
            except subprocess.TimeoutExpired:
                proc.kill(); proc.wait()
    require({p.relative_to(esp):p.read_bytes() for p in esp.rglob("*") if p.is_file()}==boot_files,
            f"{name}: guest modified boot files")
    log=args.build_dir/"serial"/f"removable-{name}.log"
    log.write_bytes(trace)
    require(step==3 and screen.exists(),f"{name}: native screen not captured\n{trace[-5000:]!r}")
    raw=screen.read_bytes()
    magic,dims,limit,pixels=raw.split(b"\n",3)
    w,h=map(int,dims.split())
    require(magic==b"P6" and limit==b"255" and len(pixels)==w*h*3,"unexpected screenshot format")
    px=lambda x,y: pixels[(y*w+x)*3:(y*w+x)*3+3]
    # Independent positions in the native-only image: dark background,
    # border, and the letters at each label's left edge.
    require(px(0,0)==b"\x15"*3 and px(22,16)==b"\xbc"*3 and px(16,30)==b"\xf4"*3
            and px(18,56)==b"\xf4"*3 and px(16,82)==b"\xf4"*3,
            "native framebuffer did not match post-EBS markers")
    if no_ps:
        require(b"EIDOLON_NATIVE_ACPI_8042 absent" in trace and
                px(16,106)==b"\x15"*3 and px(16,132)==b"\xf4"*3 and
                px(18,132)==b"\x15"*3 and px(18,134)==b"\xf4"*3,
                f"{name}: did not park without keyboard evidence")
        print(f"{name}: no 8042 flag; native display worked, no keyboard probe",flush=True)
    # Compare the differing words on the native storage-status line.
    crop=bytes(v for y in range(56,70) for x in range(112,244) for v in px(x,y))
    (log.parent/f"removable-{name}.screen.sha256").write_text(hashlib.sha256(crop).hexdigest()+"\n")
    shutil.copyfile(screen,log.parent/f"removable-{name}.ppm")
    if shell:
        for word,img in snapshots.items():
            if img.exists(): shutil.copyfile(img,log.parent/f"removable-{name}-{word}.ppm")
        def lit_points(path, points):
            require(path.exists(),f"{name}: no shell snapshot {path.name}")
            _, dims, _, body=path.read_bytes().split(b"\n",3)
            sw,sh=map(int,dims.split())
            require((sw,sh)==(w,h) and len(body)==w*h*3,f"{name}: bad shell frame")
            return tuple(body[(y*w+x)*3] for x,y in points)
        require(b"EIDOLON_NATIVE_ACPI_8042 present" in trace and px(16,106)==b"\xf4"*3,
                f"{name}: no native input prompt")
        # Probe independent stroke coordinates: HELP prints F, FACTS prints
        # the selected SHA path, and PARK displays PARKED.
        require(lit_points(snapshots["help"],[(16,132),(24,132),(18,134),(24,134),(28,132)])==(0xf4,0xf4,0x15,0x15,0x15),
                f"{name}: HELP not rendered")
        require(lit_points(snapshots["facts"],[(16,132),(18,132),(16+12*4,132),(16+12*4+8,132)])
                ==(0x15,0xf4,0xf4 if "+sha-ni" in cpu else 0x15,0xf4),
                f"{name}: wrong FACTS hardware/scalar result")
        require(lit_points(snapshots["park"],[(16,132),(24,132),(18,134)])==(0xf4,0x15,0x15),
                f"{name}: PARK not rendered")
        print(f"{name}: real QEMU PS/2 keystrokes operated the native shell",flush=True)
    print(f"{name}: direct GOP framebuffer pattern after ExitBootServices",flush=True)
    return crop


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--timeout",type=float,default=25)
    p.add_argument("--native-shell",action="store_true")
    p.add_argument("--sha-ni",action="store_true",help="require TCG to expose SHA-NI")
    args=p.parse_args()
    fw, variables=firmware()
    with tempfile.TemporaryDirectory(prefix="eid-m25-") as td:
        root=Path(td)
        launch(args,fw,variables,root,"q35-native","pc-q35-7.2","Haswell","sata")
        launch(args,fw,variables,root,"i440fx-masked","pc-i440fx-7.2","Haswell,-sse4.2","usb")
        if args.sha_ni:
            launch(args,fw,variables,root,"q35-sha-ni","pc-q35-7.2","Haswell,+sha-ni","sata")
        launch(args,fw,variables,root,"q35-corrupt","pc-q35-7.2","Haswell","sata",corrupt=True)
        require(native_screen(args,fw,variables,root)!=native_screen(args,fw,variables,root,True),
                "native screen did not distinguish verified and unverified storage")
        if args.native_shell:
            native_screen(args,fw,variables,root,shell=True,
                          cpu="Haswell,+sha-ni" if args.sha_ni else "Haswell")
            native_screen(args,fw,variables,root,shell=True,
                          cpu="Haswell,-sse4.2,-sha-ni",bus="usb")
            # Legacy i440fx FADT intentionally does not declare the 8042 flag.
            # The kernel must not assume that unadvertised ports are safe.
            native_screen(args,fw,variables,root,no_ps=True,machine="pc-i440fx-7.2",
                          cpu="Haswell,-sse4.2",bus="usb")


if __name__=="__main__":
    main()
