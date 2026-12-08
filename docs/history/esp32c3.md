# ESP32-C3: boot from SPI flash

Eidolon uses the ESP32-C3's first-stage ROM. On a reset, it loads two small
SRAM segments from flash offset zero: instructions at `0x403b0000` and data at
`0x3fc90000`. The corresponding physical SRAM areas do not overlap, despite
the instruction/data address aliases. Eidolon owns its stack and trap entry,
clears BSS, and uses UART0 as configured by the ROM. The target does not use
ESP-IDF, an application partition table, Wi-Fi, Bluetooth, or an RTOS.

## Build and run in QEMU

From the source root, with Clang, LLD and Python 3:

```sh
make esp32c3
make check-esp32c3 ESP32C3_QEMU=/path/to/espressif/qemu-system-riscv32
```

Use [Espressif's QEMU](https://github.com/espressif/qemu/releases/tag/esp-develop-9.2.2-20260417)
and keep its ROM support files alongside the installed binary. Upstream QEMU
does not provide the `esp32c3` machine. For an interactive run:

```sh
qemu-system-riscv32 -machine esp32c3 -display none -monitor none -serial stdio \
  -drive file=build/esp32c3/eidolon-esp32c3-flash.bin,if=mtd,format=raw
```

The included 4 MiB flash image is for QEMU. The compact
`eidolon-esp32c3.bin` is the ROM boot image at the start of that flash image.
It uses DIO, 40 MHz and 4 MiB flash geometry, and follows the published
[ESP32-C3 image format](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/advanced-topics/firmware-image-format.html).

The test sees a power-on SPI-flash boot and the ROM's load and entry messages,
then checks that the Eidolon kernel reports its hart/ISA, validates BSS and
SHA-256, and runs a real multiply instruction after observing the M extension.
A new run with a malformed header must stop in the ROM before entering
Eidolon. A separately built forced software-multiply run can be checked with:

```sh
make check-esp32c3 OUT=build-c3-soft RV32_EXTRA_FLAGS=-DRV32_TEST_HIDE_M \
  ESP32C3_EXPECT_MULTIPLY=software ESP32C3_QEMU=/path/to/espressif/qemu-system-riscv32
```

## Physical hardware boundary

No physical board was flashed or tested. The compact image is intended for a
spare ESP32-C3 development board with 4 MiB of flash and ordinary, non-secure
boot. Writing it at `0x0` replaces the existing second-stage bootloader;
back up your board first and consult its UART/download instructions. Do not
use the padded QEMU image on hardware. The expected console is UART0 at
115200 baud, not necessarily the board's USB Serial/JTAG port. The image
does not modify flash or eFuses once running.
