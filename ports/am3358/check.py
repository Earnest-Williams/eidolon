"""Execute a delivered MLO under a Cortex-A8 CPU with a deliberately small MMIO model."""
from pathlib import Path
from struct import unpack_from, pack_into
import sys

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_CPU_ARM_CORTEX_A8, UC_ARM_REG_CPSR

BASE = 0x402F0400
CLOCK_GPIO, CLOCK_UART, CLOCK_WDT = 0x44e000ac, 0x44e004b4, 0x44e004d4
TX_PAD, LED_PAD, CHIP_ID = 0x44e10974, 0x44e10854, 0x44e10600
UART, WDT, GPIO = 0x44e09000, 0x44e35000, 0x4804c000
LED = 1 << 21


def decode(blob):
    def word(off):
        return unpack_from("<I", blob, off)[0]
    if (len(blob) < 552 or word(0) != 64 or word(4) != 12
            or blob[8:20] != bytes(12) or blob[20:32].rstrip(b"\0") != b"CHSETTINGS"
            or blob[32:64] != b"\xff" * 32
            or blob[64:76] != bytes.fromhex("c1c0c0c00001000000000000")
            or any(blob[76:512])):
        raise ValueError("invalid disabled CHSETTINGS table")
    length, dest = word(512) - 8, word(516)
    if not 32 <= length <= 40 * 1024 or length != len(blob) - 520 or dest != BASE or length % 4:
        raise ValueError("invalid GP header")
    return dest, blob[520:]


def run(blob, fault=None):
    dest, payload = decode(blob)
    if fault == "corrupt data":
        marker = b"ODIE"
        assert payload.count(marker) == 1
        payload = payload.replace(marker, b"XDIE")
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A8)
    uc.reg_write(UC_ARM_REG_CPSR, 0x13)
    uc.mem_map(0x402f0000, 0x10000)
    uc.mem_write(0x402f0000, bytes([0xa5]) * 0x10000)
    uc.mem_write(dest, payload)
    for page in (0x44e00000, UART, 0x44e10000, WDT, GPIO):
        uc.mem_map(page, 0x1000)
    clock = {k: False for k in (CLOCK_WDT, CLOCK_UART, CLOCK_GPIO)}
    state = {"lcr": 0, "mode": 7, "dll": 0, "dlh": 0, "uart_reset": False, "fifo": False,
             "gpio_out": 0, "oe": 0xffffffff, "watchdog": [], "posted": 0,
             "txpad": False, "ledpad": False, "parked": False}
    output = bytearray()

    def read(_uc, _access, a, size, _value, _user):
        assert size == 4
        if a in clock:
            v = 2 if clock[a] else 0x30000
        elif a == WDT + 0x34:
            assert clock[CLOCK_WDT]
            v = 0x10 if state["posted"] or fault == "stalled watchdog" else 0
            state["posted"] = max(0, state["posted"] - 1)
        elif a == UART + 0x58:
            v = int(state["uart_reset"] and fault != "UART reset stall")
        elif a == UART + 0x14:
            assert state["mode"] == 0 and state["fifo"]
            v = 0x60
        elif a == CHIP_ID:
            v = 0x2b94402f if fault != "foreign SoC" else 0x2000102f
        elif a == GPIO + 0x134:
            assert clock[CLOCK_GPIO]
            v = state["oe"]
        else:
            raise AssertionError(f"unexpected MMIO read 0x{a:x}")
        uc.mem_write(a, v.to_bytes(4, "little"))

    def write(_uc, _access, a, size, v, _user):
        assert size == 4
        if a in clock:
            assert v & 3 == 2
            clock[a] = not (a == CLOCK_GPIO and fault == "GPIO clock stall")
        elif a == WDT + 0x48:
            assert clock[CLOCK_WDT] and state["posted"] == 0
            assert v == (0xaaaa, 0x5555)[len(state["watchdog"])]
            state["watchdog"].append(v)
            state["posted"] = 2
        elif a == TX_PAD:
            assert v == 0
            state["txpad"] = True
        elif a == UART + 0x54:
            assert clock[CLOCK_UART] and state["txpad"] and v == 2
            state["uart_reset"] = True
        elif a == UART + 0x20:
            assert state["uart_reset"] and v in (7, 0)
            if v == 0:
                assert (state["mode"], state["lcr"], state["dll"], state["dlh"]) == (7, 3, 26, 0)
            state["mode"] = v
        elif a == UART + 0x0c:
            assert v in (0x80, 3)
            state["lcr"] = v
        elif a in (UART, UART + 4) and state["lcr"] == 0x80:
            assert state["mode"] == 7
            state["dll" if a == UART else "dlh"] = v
        elif a == UART + 8:
            assert state["mode"] == 0 and state["lcr"] == 3 and v == 7
            state["fifo"] = True
        elif a == UART:
            assert state["lcr"] == 3 and state["mode"] == 0 and state["fifo"]
            output.append(v)
        elif a == LED_PAD:
            assert clock[CLOCK_GPIO] and v == 7
            state["ledpad"] = True
        elif a == GPIO + 0x194:
            assert state["ledpad"] and v == LED
            state["gpio_out"] |= v
        elif a == GPIO + 0x134:
            assert v == (0xffffffff ^ LED) and state["gpio_out"] == LED
            state["oe"] = v
        else:
            raise AssertionError(f"unexpected MMIO write 0x{a:x} = 0x{v:x}")

    def stop_on_wfi(_uc, addr, size, _user):
        assert size == 4
        if uc.mem_read(addr, 4) == bytes.fromhex("03f020e3"):
            state["parked"] = True
            uc.emu_stop()

    for page in (0x44e00000, UART, 0x44e10000, WDT, GPIO):
        uc.hook_add(UC_HOOK_MEM_READ, read, begin=page, end=page + 0xfff)
        uc.hook_add(UC_HOOK_MEM_WRITE, write, begin=page, end=page + 0xfff)
    uc.hook_add(UC_HOOK_CODE, stop_on_wfi, begin=dest, end=dest + len(payload))
    uc.emu_start(dest, dest + len(payload), count=3_000_000)
    log = output.decode("ascii")
    assert state["parked"], log
    assert fault or state["watchdog"] == [0xaaaa, 0x5555]
    if fault:
        msg = {"foreign SoC": "unsupported CPU or SoC", "stalled watchdog": "watchdog stop failed",
               "GPIO clock stall": "GPIO1 clock failed", "UART reset stall": "",
               "corrupt data": "bad startup memory"}[fault]
        assert msg in log and "AM3358 boot OK" not in log and state["oe"] & LED, log
        assert fault != "UART reset stall" or log == "", log
        print(f"{fault}: refused boot success")
    else:
        assert "AM335x SRAM entry" in log and "device=0x2b94402f" in log, log
        assert "startup memory and shared SHA-256 OK" in log, log
        assert "AM3358 boot OK" in log and not state["oe"] & LED, log
        print(log.strip().replace("\r", ""))
        print("USR0 GPIO driven high; watchdog stop sequence observed")


if __name__ == "__main__":
    image = Path(sys.argv[1]).read_bytes()
    bad = bytearray(image)
    pack_into("<I", bad, 516, 0x80000000)
    for invalid in (bad, image[:-1]):
        try:
            decode(invalid)
        except ValueError:
            pass
        else:
            raise AssertionError("invalid header/payload accepted")
    print("MLO: rejected DDR load address and truncated payload")
    run(image)
    for failure in ("foreign SoC", "corrupt data", "stalled watchdog", "GPIO clock stall", "UART reset stall"):
        run(image, failure)
