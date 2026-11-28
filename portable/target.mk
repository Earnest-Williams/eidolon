PORT_COMMON = portable/vm.c portable/demo.c
PORT_HEADERS = portable/vm.h $(OUT)/capsule.h

$(OUT)/demo.eidb $(OUT)/capsule.h &: portable/demo.eid portable/pack.py
	mkdir -p "$(OUT)"
	$(PYTHON) portable/pack.py portable/demo.eid "$(OUT)/demo.eidb" "$(OUT)/capsule.h"

$(eval $(call build_efi,portable-x64,0,0,$(PORT_COMMON) portable/x64.c $(PORT_HEADERS),-DEIDOLON_PORTABLE=1))

$(OUT)/portable-fe310/eidolon.elf: $(PORT_COMMON) $(PORT_HEADERS) ports/rv32/start.S ports/rv32/runtime.c ports/rv32/kernel.c ports/rv32/board.h ports/fe310/uart.c ports/fe310/xip.ld src/trial_hash.c src/hash.h portable/target.mk
	mkdir -p "$(@D)"
	set -e; for f in ports/rv32/start.S ports/rv32/kernel.c ports/rv32/runtime.c ports/fe310/uart.c src/trial_hash.c $(PORT_COMMON); do \
		name=$$(basename "$$f"); $(CLANG) $(FE310_CC_FLAGS) -Iportable -I"$(OUT)" -DEIDOLON_PORTABLE=1 -c "$$f" -o "$(@D)/$${name%.*}.o"; done
	$(RV32_LD) --no-relax --gc-sections --fatal-warnings --build-id=none -T ports/fe310/xip.ld -o "$@" $(addprefix $(@D)/,start.o kernel.o runtime.o uart.o trial_hash.o vm.o demo.o)

.PHONY: portable portable-x64 portable-fe310 check-portable
portable: $(OUT)/demo.eidb portable-x64 portable-fe310
portable-x64: $(OUT)/portable-x64/BOOTX64.EFI
portable-fe310: $(OUT)/portable-fe310/eidolon.elf
$(OUT)/portable-host-check: portable/check_host.c $(PORT_COMMON) $(PORT_HEADERS)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -I"$(OUT)" portable/check_host.c $(PORT_COMMON) -o "$@"

check-portable: portable $(OUT)/portable-host-check
	$(OUT)/portable-host-check
	$(PYTHON) portable/check.py "$(OUT)" "$(MACHINE)" "$(QEMU_FE310)"
