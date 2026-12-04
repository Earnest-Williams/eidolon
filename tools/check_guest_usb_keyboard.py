#!/usr/bin/env python3
"""Exercise the x64 boot-protocol USB keyboard through QEMU's HID device."""
from argparse import ArgumentParser, Namespace
import json
import os
from pathlib import Path
import tempfile
import time

from check_boot import firmware
from check_guest_local_console import LUAU, Qmp
from keyboard_keys import chord
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image


class PipeQmp(Qmp):
    """Reuse the QMP event handling and typing helpers without Unix sockets."""
    def __init__(self, path: Path):
        self.sender = os.open(str(path)+".in",os.O_RDWR)
        self.receiver = os.open(str(path)+".out",os.O_RDWR|os.O_NONBLOCK)
        self.pending = b""
        require("QMP" in self.receive(), "QMP greeting missing")
        self.run("qmp_capabilities")

    def __enter__(self):
        return self

    def __exit__(self, *_):
        os.close(self.sender)
        os.close(self.receiver)

    def receive(self):
        deadline = time.monotonic()+15
        while b"\n" not in self.pending:
            try:
                self.pending += os.read(self.receiver,65536)
            except BlockingIOError:
                require(time.monotonic()<deadline,"QMP pipe timeout")
                time.sleep(0.005)
        line, _, self.pending = self.pending.partition(b"\n")
        return json.loads(line)

    def run(self, op, **args):
        p=json.dumps({"execute":op, "arguments":args}).encode()+b"\n"
        require(os.write(self.sender,p)==len(p),"short QMP write")
        while True:
            r=self.receive()
            if "event" in r:
                continue
            require("return" in r,f"QMP {op}: {r}")
            return r["return"]


def profile(args, root):
    image = root/"fs.raw"
    image.write_bytes(build_image(224,{"/work/seed":b"seed"}))
    code, variables = firmware()
    run = Namespace(**vars(args))
    run.selector = "guest-native-source"
    run.machine = args.machine+",i8042=off"
    run.qmp_pipe = True
    run.echo = True
    board = ("-device","qemu-xhci,id=xhci,bus=pcie.0,addr=0x08")
    trace=root/"usb.trace"
    run.qemu_extra = [*board,"-device","usb-kbd,id=keyboard,bus=xhci.0",
                      "-trace",f"enable=usb_desc_device,file={trace}"]
    with boot(run,code,variables,root/"keyboard",image,512,"usb-keyboard") as s:
        require(b"EIDOLON_USB_KEYBOARD ready transport=poll" in s.log and
                b"EIDOLON_KEYBOARD ps2 ready" not in s.log,"not a USB-only keyboard boot")
        with PipeQmp(root/"keyboard"/"qmp") as q:
            q.type("time\r")
            require(b"monotonic_ns=" in s.wait(TOP),"USB did not enter the native console command")
            s.command("keyboard layout uk",TOP,b"keyboard layout=uk ps2=unavailable usb=ready")
            q.keys(["shift","3"],["ret"])
            require(b"unsupported bytes 0xC2 0xA3" in s.wait(b"(printable ASCII only)"),
                    "USB did not use the UK layout")
            s.wait(TOP)
            q.keys(["ctrl","u"],["ret"])
            s.wait(TOP)
            s.command("keyboard layout us",TOP,b"keyboard layout=us")
            s.command("eid",LUAU)
            script=(
                "keyboard.capture(true); local t={}; "
                "repeat local e=keyboard.next(300); if not e then break end; "
                "t[#t+1]=e.key..(e.down and '+' or '-')..(e.text or '').."
                "(e.shift and 'S' or '') until e.key=='enter' and not e.down; "
                "print('USBKEYS '..table.concat(t,' '))")
            s.vm.stdin.write(script.encode()+b"\r")
            s.vm.stdin.flush()
            time.sleep(.12)
            q.keys(["shift","a"],["b"],["up"],["ret"])
            out=s.wait(LUAU)
            line=next((x for x in out.splitlines() if x.startswith(b"USBKEYS ")),b"")
            got=line.split()[1:]
            for event in (b"shift+S",b"a+AS",b"shift-",b"b+b",b"b-",b"up+",b"up-",b"enter+",b"enter-"):
                require(event in got,f"missing {event!r} in {out!r}")
            require(b"a-" in got or b"a-S" in got, f"missing a release in {out!r}")
            # Keys typed while a program computes are not read until it
            # waits again. The controller holds them as queued reports; the
            # device alone holds 16 events, and this line is about 70.
            s.command("keyboard.capture(false)",LUAU)
            # Busy for 0.7 s by the guest clock, not a fixed iteration count:
            # that stays inside the per-input deadline (a timer budget) on any
            # host. os.clock is read rarely to stay inside the request budget.
            loop=("local t=os.clock() for i=1,1e12 do if i%100000==0 and "
                  "os.clock()-t>0.7 then break end end "
                  "print('BUSY '..math.floor((os.clock()-t)*1000))")
            s.vm.stdin.write(loop.encode()+b"\r")
            s.vm.stdin.flush()
            lead=.15
            time.sleep(lead)
            began=time.monotonic()
            for ch in 'print(("qwertyuiop"):upper())\r':
                q.run("send-key",keys=[{"type":"qcode","data":k} for k in chord(ch)],
                      **{"hold-time":8})
                time.sleep(.012)
            typed=time.monotonic()-began
            out=s.wait(b"QWERTYUIOP\r\n")
            require(b"error" not in out.lower(),f"burst while busy: {out!r}")
            busy=next((x for x in out.splitlines() if x.startswith(b"BUSY ")),b"")
            # At least half the burst (well over 16 events) landed while busy.
            require(bool(busy) and int(busy.split()[1])/1000>lead+typed/2,
                    f"typing took {typed:.2f}s; too little overlapped the loop: {out!r}")
            s.wait(LUAU)
            s.command(":quit",TOP)
            # More than 255 reports worth of keys. This verifies that both
            # the producer and completion rings can wrap, not just first use.
            for _ in range(27):
                q.type("time\r")
                require(b"monotonic_ns=" in s.wait(TOP),"USB input stopped before/after ring wrap")
            q.run("device_del",id="keyboard")
            s.wait(b"EIDOLON_USB_KEYBOARD stopped")
            s.command("time",TOP,b"time ")
    # Prove the device actually returned fewer bytes than requested.
    require("query device, len 64, ret 18" in trace.read_text(),
            "the boot path did not receive a standard short device descriptor")
    # A directly attached HID mouse is not a boot keyboard; it cannot bind.
    run.qemu_extra=[*board,"-device","usb-mouse,bus=xhci.0"]
    with boot(run,code,variables,root/"mouse",image,512,"usb-mouse-refused") as s:
        require(b"EIDOLON_USB_KEYBOARD refused" in s.log and
                b"EIDOLON_USB_KEYBOARD ready" not in s.log,"non-keyboard HID was enabled")
        s.command("time",TOP,b"time ")
    print("Q35 USB boot keyboard: prompt, UK layout, Luau events, typing while busy, ring wrap, disconnect and serial fallback PASS",
          flush=True)


def main():
    p=ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    args=p.parse_args()
    args.build_dir=args.build_dir.resolve()
    with tempfile.TemporaryDirectory(prefix="eid-usb-key-") as tmp:
        profile(args,Path(tmp))


if __name__=="__main__":
    main()
