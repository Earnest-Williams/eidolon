# Espressif's fork provides the esp32c3 machine; upstream QEMU does not.
ESP32C3_QEMU ?= qemu-system-riscv32
ESP32C3_EXPECT_MULTIPLY ?= M
RV32_LD ?= ld.lld
ESP32C3_DIR = $(OUT)/esp32c3
ESP32C3_FLAGS = --target=riscv32-none-elf -march=rv32ic_zicsr -mabi=ilp32 -mno-relax -msmall-data-limit=0 \
	-ffreestanding -fno-stack-protector -ffunction-sections -fdata-sections -Os -Wall -Wextra -Werror -Isrc -Iports/rv32 $(RV32_EXTRA_FLAGS)
ESP32C3_SOURCES = ports/rv32/start.S ports/rv32/kernel.c ports/rv32/runtime.c src/trial_hash.c ports/esp32c3/board.c
ESP32C3_LINKER = ports/esp32c3/start.ld

.PHONY: esp32c3 check-esp32c3
esp32c3: $(ESP32C3_DIR)/eidolon-esp32c3.bin $(ESP32C3_DIR)/eidolon-esp32c3-flash.bin

$(ESP32C3_DIR)/eidolon.elf: $(ESP32C3_SOURCES) $(ESP32C3_LINKER) ports/rv32/board.h src/hash.h ports/esp32c3/target.mk
	mkdir -p "$(@D)"
	$(CLANG) $(ESP32C3_FLAGS) -c ports/rv32/start.S -o "$(@D)/start.o"
	$(CLANG) $(ESP32C3_FLAGS) -c ports/rv32/kernel.c -o "$(@D)/kernel.o"
	$(CLANG) $(ESP32C3_FLAGS) -fno-builtin -c ports/rv32/runtime.c -o "$(@D)/runtime.o"
	$(CLANG) $(ESP32C3_FLAGS) -c src/trial_hash.c -o "$(@D)/hash.o"
	$(CLANG) $(ESP32C3_FLAGS) -c ports/esp32c3/board.c -o "$(@D)/board.o"
	$(RV32_LD) --no-relax --gc-sections --fatal-warnings --build-id=none -T "$(ESP32C3_LINKER)" \
		-o "$@" "$(@D)/start.o" "$(@D)/kernel.o" "$(@D)/runtime.o" "$(@D)/hash.o" "$(@D)/board.o"

$(ESP32C3_DIR)/eidolon-esp32c3.bin: $(ESP32C3_DIR)/eidolon.elf ports/esp32c3/image.py
	$(PYTHON) ports/esp32c3/image.py elf "$<" "$@"

$(ESP32C3_DIR)/eidolon-esp32c3-flash.bin: $(ESP32C3_DIR)/eidolon-esp32c3.bin ports/esp32c3/image.py
	$(PYTHON) ports/esp32c3/image.py flash "$<" "$@"

check-esp32c3: esp32c3
	$(PYTHON) ports/esp32c3/check.py "$(ESP32C3_QEMU)" "$(ESP32C3_DIR)/eidolon-esp32c3.bin" "$(ESP32C3_DIR)/eidolon-esp32c3-flash.bin" "$(ESP32C3_EXPECT_MULTIPLY)"
