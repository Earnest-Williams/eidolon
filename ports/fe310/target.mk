# SiFive FE310 / original HiFive1 payload address.
FE310_DIR = $(OUT)/fe310
RV32_LD ?= ld.lld
FE310_CC_FLAGS = --target=riscv32-none-elf -march=rv32ic_zicsr -mabi=ilp32 \
	-mno-relax -msmall-data-limit=0 -ffreestanding -fno-builtin -fno-stack-protector \
	-ffunction-sections -fdata-sections -Os -Wall -Wextra -Werror -Isrc -Iports/rv32 \
	$(RV32_EXTRA_FLAGS)
QEMU_FE310 ?= qemu-system-riscv32

.PHONY: fe310 check-fe310
fe310: $(FE310_DIR)/eidolon-fe310.elf

$(FE310_DIR)/eidolon-fe310.elf: ports/rv32/start.S ports/rv32/kernel.c ports/rv32/runtime.c ports/rv32/board.h src/trial_hash.c src/hash.h ports/fe310/uart.c ports/fe310/xip.ld ports/fe310/target.mk Makefile
	mkdir -p "$(@D)"
	$(CLANG) $(FE310_CC_FLAGS) -c ports/rv32/start.S -o "$(@D)/start.o"
	$(CLANG) $(FE310_CC_FLAGS) -c ports/rv32/kernel.c -o "$(@D)/kernel.o"
	$(CLANG) $(FE310_CC_FLAGS) -c ports/fe310/uart.c -o "$(@D)/uart.o"
	$(CLANG) $(FE310_CC_FLAGS) -c src/trial_hash.c -o "$(@D)/hash.o"
	$(CLANG) $(FE310_CC_FLAGS) -c ports/rv32/runtime.c -o "$(@D)/runtime.o"
	$(RV32_LD) --no-relax --gc-sections --fatal-warnings --build-id=none -T ports/fe310/xip.ld \
		-o "$@" "$(@D)/start.o" "$(@D)/kernel.o" "$(@D)/uart.o" "$(@D)/hash.o" "$(@D)/runtime.o"

check-fe310: fe310
	$(PYTHON) ports/fe310/check.py "$(QEMU_FE310)" "$(FE310_DIR)/eidolon-fe310.elf"
