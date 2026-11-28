# StarFive VisionFive 2 supervisor boot payload, loaded by U-Boot.
JH7110_DIR = $(OUT)/jh7110
RV64_LD ?= ld.lld
JH7110_FLAGS = --target=riscv64-none-elf -march=rv64imac_zicsr -mabi=lp64 \
	-mcmodel=medany -mno-relax -msmall-data-limit=0 -ffreestanding -fno-builtin \
	-fno-stack-protector -fno-jump-tables -ffunction-sections -fdata-sections -Os -Wall -Wextra -Werror -Isrc -Iports/jh7110
QEMU_JH7110 ?= qemu-system-riscv64
JH7110_OPENSBI ?= /usr/lib/riscv64-linux-gnu/opensbi/generic/fw_dynamic.bin
JH7110_UBOOT ?= /usr/lib/u-boot/qemu-riscv64_smode/u-boot.bin
JH7110_MFORMAT ?= mformat
JH7110_MCOPY ?= mcopy
JH7110_TEST_DTB ?=

.PHONY: jh7110 check-jh7110
jh7110: $(JH7110_DIR)/eidolon-jh7110.Image

$(JH7110_DIR)/eidolon-jh7110.elf: ports/jh7110/start.S ports/jh7110/kernel.c ports/jh7110/fdt.c ports/jh7110/fdt.h ports/jh7110/image.ld ports/jh7110/target.mk src/trial_hash.c src/hash.h ports/rv32/runtime.c Makefile
	mkdir -p "$(@D)"
	$(CLANG) $(JH7110_FLAGS) -c ports/jh7110/start.S -o "$(@D)/start.o"
	$(CLANG) $(JH7110_FLAGS) -c ports/jh7110/kernel.c -o "$(@D)/kernel.o"
	$(CLANG) $(JH7110_FLAGS) -c ports/jh7110/fdt.c -o "$(@D)/fdt.o"
	$(CLANG) $(JH7110_FLAGS) -c src/trial_hash.c -o "$(@D)/hash.o"
	$(CLANG) $(JH7110_FLAGS) -c ports/rv32/runtime.c -o "$(@D)/runtime.o"
	$(RV64_LD) --no-relax --emit-relocs --gc-sections --fatal-warnings --build-id=none -T ports/jh7110/image.ld \
		-o "$@" "$(@D)/start.o" "$(@D)/kernel.o" "$(@D)/fdt.o" "$(@D)/hash.o" "$(@D)/runtime.o"

$(JH7110_DIR)/eidolon-jh7110.Image: $(JH7110_DIR)/eidolon-jh7110.elf ports/jh7110/image.py
	$(PYTHON) ports/jh7110/image.py "$<" "$@"

check-jh7110: jh7110
	$(PYTHON) ports/jh7110/check.py "$(QEMU_JH7110)" "$(JH7110_OPENSBI)" "$(JH7110_UBOOT)" \
		"$(JH7110_MFORMAT)" "$(JH7110_MCOPY)" "$(JH7110_DIR)/eidolon-jh7110.Image" "$(JH7110_TEST_DTB)"
