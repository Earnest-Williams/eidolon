# Upstream SERV is an external test dependency. The payload builds without RTL.
SERV_DIR = $(OUT)/serv
SERV_RTL ?= $(OUT)/deps/serv
SERV_RTL_REV = 7d9cde4e6ca4f4c84d7512a752a4c187537dd373
IVERILOG ?= iverilog
VVP ?= vvp
RV32_LD ?= ld.lld
SERV_FLAGS = --target=riscv32-none-elf -march=rv32i -mabi=ilp32 -mno-relax -msmall-data-limit=0 \
	-ffreestanding -fno-stack-protector -ffunction-sections -fdata-sections -Os -Wall -Wextra -Werror -Isrc
SERV_CORE = $(addprefix $(SERV_RTL)/rtl/,serv_bufreg.v serv_bufreg2.v serv_alu.v serv_csr.v serv_ctrl.v \
	serv_decode.v serv_immdec.v serv_mem_if.v serv_rf_if.v serv_rf_ram_if.v serv_rf_ram.v serv_state.v \
	serv_debug.v serv_top.v serv_rf_top.v serv_aligner.v serv_compdec.v)

.PHONY: serv check-serv
serv: $(SERV_DIR)/eidolon-serv.hex

$(SERV_DIR)/eidolon.elf: ports/serv/start.S ports/serv/seed.c ports/serv/ram.ld ports/serv/target.mk src/trial_hash.c src/hash.h ports/rv32/runtime.c
	mkdir -p "$(@D)"
	$(CLANG) $(SERV_FLAGS) -c ports/serv/start.S -o "$(@D)/start.o"
	$(CLANG) $(SERV_FLAGS) -c ports/serv/seed.c -o "$(@D)/seed.o"
	$(CLANG) $(SERV_FLAGS) -c src/trial_hash.c -o "$(@D)/hash.o"
	$(CLANG) $(SERV_FLAGS) -fno-builtin -c ports/rv32/runtime.c -o "$(@D)/runtime.o"
	$(RV32_LD) --no-relax --gc-sections --fatal-warnings --build-id=none -T ports/serv/ram.ld \
		-o "$@" "$(@D)/start.o" "$(@D)/seed.o" "$(@D)/hash.o" "$(@D)/runtime.o"

$(SERV_DIR)/eidolon-serv.hex $(SERV_DIR)/bad-oracle.hex &: $(SERV_DIR)/eidolon.elf ports/serv/ram_image.py
	$(PYTHON) ports/serv/ram_image.py "$<" "$(SERV_DIR)/eidolon-serv.hex" "$(SERV_DIR)/bad-oracle.hex"

check-serv: $(SERV_DIR)/eidolon-serv.hex $(SERV_DIR)/bad-oracle.hex
	test "$$(git -C "$(SERV_RTL)" rev-parse HEAD)" = "$(SERV_RTL_REV)"
	git -C "$(SERV_RTL)" diff --quiet HEAD -- rtl
	$(IVERILOG) -g2012 -s serv_tb -o "$(SERV_DIR)/serv_tb.vvp" ports/serv/serv_tb.v $(SERV_CORE)
	$(VVP) "$(SERV_DIR)/serv_tb.vvp" +image="$(SERV_DIR)/eidolon-serv.hex"
	$(VVP) "$(SERV_DIR)/serv_tb.vvp" +image="$(SERV_DIR)/bad-oracle.hex" +expect-bad-hash
