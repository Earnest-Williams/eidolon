CLANG ?= clang
PE_LINK ?= lld-link
HOST_CC ?= cc
PYTHON ?= python3
OUT ?= build
MACHINE ?= pc-q35-7.2
COMMON = -Isrc --target=x86_64-unknown-windows-msvc -ffreestanding -fno-stack-protector -mno-red-zone -Wall -Wextra -Werror -O2
SOURCES = src/seed.c src/kernel.c src/serial.c src/pci.c src/cells.c src/compose.c src/cpu.c src/block.c src/txn.c src/entry.S
HEADERS = src/probe_acpi.h src/efi.h src/handoff.h src/serial.h src/x86_io.h src/pci.h src/cells.h src/compose.h src/cpu.h src/driver_lab.h src/block.h src/txn.h
VARIANTS = boot retry reject io io-reopen txn txn-recover trial-old trial-new trial-selector lab41 lab83 cpu-on cpu-off
TRIAL_SOURCES = src/trial_wire.c src/trial_hash.c src/trial_kernel.c src/watchdog.c
TRIAL_HEADERS = src/hash.h src/trial_wire.h src/trial.h src/watchdog.h

.PHONY: all check check-cpu check-catalog check-tune clean
all: $(OUT)/boot/BOOTX64.EFI
check: $(OUT)/host/check_cells $(OUT)/host/check_trial $(OUT)/host/check_compose $(foreach v,$(VARIANTS),$(OUT)/$(v)/BOOTX64.EFI)
	$(OUT)/host/check_cells
	$(OUT)/host/check_trial
	$(OUT)/host/check_compose
	$(PYTHON) tools/check_plan.py
	$(PYTHON) tools/check_boot.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_block.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_txn.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_trial.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_watchdog.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_driver_lab.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_cpu.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	+$(PYTHON) tools/check_catalog.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	+$(PYTHON) tools/check_tune.py --machine "$(MACHINE)" --build-dir "$(OUT)"

check-tune: $(OUT)/boot/BOOTX64.EFI
	+$(PYTHON) tools/check_tune.py --machine "$(MACHINE)" --build-dir "$(OUT)"

check-catalog: $(OUT)/boot/BOOTX64.EFI
	+$(PYTHON) tools/check_catalog.py --machine "$(MACHINE)" --build-dir "$(OUT)"

check-cpu: $(foreach v,boot cpu-on cpu-off trial-selector trial-old trial-new,$(OUT)/$(v)/BOOTX64.EFI)
	$(PYTHON) tools/check_cpu.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(OUT)/host/check_cells: tests/check_cells.c src/cells.c $(HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -pedantic -O2 -Isrc tests/check_cells.c src/cells.c -o $@

$(OUT)/host/check_trial: tests/check_trial.c src/trial.c src/trial.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -pedantic -O2 -Isrc tests/check_trial.c src/trial.c -o $@

$(OUT)/host/check_compose: tests/check_compose.c src/compose.c $(HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -pedantic -O2 -Isrc tests/check_compose.c src/compose.c -o $@

# Images that pass these in their flags also get them on the shared objects
# below, so the linker can drop unreferenced functions everywhere.
SECTION_FLAGS = -ffunction-sections -fdata-sections
GUEST_KERNEL_PARTS := $(wildcard guest/kernel_*.inc)
# The kernel revision a replay recording names (docs/native-replay.md): the
# commit, marked dirty when the tree differs from it. Written when make
# reads this file, and only when it changes, so an unchanged tree rebuilds
# nothing and make -q sees it up to date.
KERNEL_REVISION_WRITTEN := $(shell mkdir -p "$(OUT)"; rev=$$(git rev-parse --short=12 HEAD 2>/dev/null || echo unknown); \
	if [ "$$rev" != unknown ] && ! git diff --quiet HEAD -- 2>/dev/null; then rev="$$rev-dirty"; fi; \
	printf '\043define EIDOLON_KERNEL_REVISION "%s"\n' "$$rev" > "$(OUT)/kernel_revision.h.tmp"; \
	if cmp -s "$(OUT)/kernel_revision.h.tmp" "$(OUT)/kernel_revision.h"; then rm -f "$(OUT)/kernel_revision.h.tmp"; \
	else mv "$(OUT)/kernel_revision.h.tmp" "$(OUT)/kernel_revision.h"; fi)
$(OUT)/kernel_revision.h: ;
define build_efi
$(OUT)/$(1)/BOOTX64.EFI: $(SOURCES) $(HEADERS) $(TRIAL_HEADERS) $(4) $(6) $(if $(filter guest/guest_kernel.c,$(4)),$(GUEST_KERNEL_PARTS) $(OUT)/kernel_revision.h) Makefile
	mkdir -p $$(@D)
	$(CLANG) $(COMMON) -DEIDOLON_TEST_STALE_KEY=$(2) $(if $(filter src/probe_acpi.c,$(4)),-DEIDOLON_SEED_ACPI=1) $(if $(filter src/display.c,$(4)),-DEIDOLON_SEED_DISPLAY=1) $(if $(filter src/pci_ecam.c,$(4)),-DEIDOLON_SEED_ECAM=1) $(5) -c src/seed.c -o $$(@D)/seed.obj
	$(CLANG) $(COMMON) -DEIDOLON_BLOCK_TEST_MODE=$(3) $(if $(filter src/pci_ecam.c,$(4)),-DEIDOLON_PCI_ECAM=1) $(5) -c src/kernel.c -o $$(@D)/kernel.obj
	$(CLANG) $(COMMON) $(filter $(SECTION_FLAGS),$(5)) -c src/serial.c -o $$(@D)/serial.obj
	$(CLANG) $(COMMON) $(filter $(SECTION_FLAGS),$(5)) -c src/pci.c -o $$(@D)/pci.obj
	$(CLANG) $(COMMON) $(filter $(SECTION_FLAGS),$(5)) -c src/cells.c -o $$(@D)/cells.obj
	$(CLANG) $(COMMON) $(filter $(SECTION_FLAGS),$(5)) -c src/compose.c -o $$(@D)/compose.obj
	$(CLANG) $(COMMON) $(5) -c src/cpu.c -o $$(@D)/cpu.obj
	$(if $(6),$(CLANG) $(COMMON) $(5) -c $(6) -o $$(@D)/cpu_avx2.obj)
	$(CLANG) $(COMMON) $(5) -c src/block.c -o $$(@D)/block.obj
	$(CLANG) $(COMMON) $(filter $(SECTION_FLAGS),$(5)) -c src/txn.c -o $$(@D)/txn.obj
	$(CLANG) --target=x86_64-unknown-windows-msvc -Wall -Werror -c src/entry.S -o $$(@D)/entry.obj
	$(if $(4),set -e; $(foreach c,$(filter %.c,$(4)),$(CLANG) $(COMMON) $(5) -I"$(OUT)" -c $(c) -o $$(@D)/$(notdir $(c:.c=.obj));))
	$(PE_LINK) /subsystem:efi_application /entry:efi_main /machine:x64 /nodefaultlib /dynamicbase /timestamp:0 /out:$$@ $$(@D)/seed.obj $$(@D)/kernel.obj $$(@D)/serial.obj $$(@D)/pci.obj $$(@D)/cells.obj $$(@D)/compose.obj $$(@D)/cpu.obj $(if $(6),$$(@D)/cpu_avx2.obj) $$(@D)/block.obj $$(@D)/txn.obj $$(@D)/entry.obj $(foreach c,$(filter %.c,$(4)),$$(@D)/$(notdir $(c:.c=.obj))) $(filter %.obj,$(4))
endef

# The host generator creates an exact bounded candidate under OUT. Include its
# metadata only in tune.obj; discovery and boot CPU code stay baseline.
$(eval $(call build_efi,tune,0,0,src/tune.c $(OUT)/tune_config.h,-DEIDOLON_TUNE_VARIANT=1,$(OUT)/generated_xor.S))

$(eval $(call build_efi,cpu-on,0,0,,-DEIDOLON_CPU_FIXTURE=1,src/cpu_avx2.S))
$(eval $(call build_efi,cpu-off,0,0,,-DEIDOLON_CPU_FIXTURE=2,src/cpu_avx2.S))

ECAM_SOURCES = src/pci_ecam.c src/pci_ecam.h
$(eval $(call build_efi,boot,0,0,$(ECAM_SOURCES) src/probe_acpi.c))

.PHONY: check-pci-ecam
check-pci-ecam: $(OUT)/boot/BOOTX64.EFI $(OUT)/host/check_pci_ecam
	$(OUT)/host/check_pci_ecam
	$(PYTHON) tools/check_pci_ecam.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(OUT)/host/check_pci_ecam: tests/check_pci_ecam.c src/probe_acpi.c src/pci.c $(ECAM_SOURCES) $(HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -pedantic -Isrc tests/check_pci_ecam.c src/probe_acpi.c src/pci.c src/pci_ecam.c -o "$@"

$(eval $(call build_efi,display-probe,0,0,src/display_probe.c src/display_probe.h src/display.c src/display.h src/uefi_probe.h,-DEIDOLON_DISPLAY_PROBE=1))
.PHONY: check-display-probe
check-display-probe: $(OUT)/display-probe/BOOTX64.EFI
	$(PYTHON) tools/check_display_probe.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(eval $(call build_efi,retry,1,0))
$(eval $(call build_efi,reject,2,0))
$(eval $(call build_efi,io,0,1))
$(eval $(call build_efi,io-reopen,0,2))
$(eval $(call build_efi,txn,0,3))
$(eval $(call build_efi,txn-recover,0,4))

$(eval $(call build_efi,trial-old,0,5,$(TRIAL_SOURCES),-DEIDOLON_TRIAL_SLOT=0))
$(eval $(call build_efi,trial-new,0,6,$(TRIAL_SOURCES),-DEIDOLON_TRIAL_SLOT=1))
$(eval $(call build_efi,catalog-avx2,0,6,$(TRIAL_SOURCES),-DEIDOLON_TRIAL_SLOT=1 -DEIDOLON_CPU_FIXTURE=1 -DEIDOLON_CATALOG_CANDIDATE=1,src/cpu_avx2.S))

.PRECIOUS: $(OUT)/lab%/generated_driver.c
$(OUT)/lab%/generated_driver.c: lab/device.py lab/learner.py lab/train.py Makefile
	mkdir -p $(@D)
	$(PYTHON) lab/train.py --seed "$*" --output "$@"

$(eval $(call build_efi,lab41,0,0,src/driver_lab.c $(OUT)/lab41/generated_driver.c,-DEIDOLON_DRIVER_LAB=1))
$(eval $(call build_efi,lab83,0,0,src/driver_lab.c $(OUT)/lab83/generated_driver.c,-DEIDOLON_DRIVER_LAB=1))

$(OUT)/trial-selector/BOOTX64.EFI: src/trial_selector.c src/trial.c src/trial_wire.c src/trial_hash.c src/serial.c src/watchdog.c $(HEADERS) $(TRIAL_HEADERS) Makefile
	mkdir -p $(@D)
	set -e; for name in trial_selector trial trial_wire trial_hash serial watchdog; do $(CLANG) $(COMMON) -c src/$$name.c -o $(@D)/$$name.obj; done
	$(PE_LINK) /subsystem:efi_application /entry:efi_main /machine:x64 /nodefaultlib /dynamicbase /timestamp:0 /out:$@ $(foreach n,trial_selector trial trial_wire trial_hash serial watchdog,$(@D)/$(n).obj)

$(OUT)/catalog-selector/BOOTX64.EFI: src/trial_selector.c src/trial.c src/trial_wire.c src/trial_hash.c src/serial.c src/watchdog.c src/cpu.c $(HEADERS) $(TRIAL_HEADERS) $(OUT)/catalog_pins.h Makefile
	mkdir -p $(@D)
	set -e; for name in trial_selector trial trial_wire trial_hash serial watchdog cpu; do $(CLANG) $(COMMON) -DEIDOLON_CATALOG_SELECTOR=1 -I"$(OUT)" -c src/$$name.c -o $(@D)/$$name.obj; done
	$(PE_LINK) /subsystem:efi_application /entry:efi_main /machine:x64 /nodefaultlib /dynamicbase /timestamp:0 /out:$@ $(foreach n,trial_selector trial trial_wire trial_hash serial watchdog cpu,$(@D)/$(n).obj)

clean:
	rm -rf "$(OUT)"

# RP2040 SRAM-only port. An independent seed and board binding, no EFI required.
ARM_LD ?= ld.lld
RP_DIR = $(OUT)/rp2040
RP_FLAGS = --target=arm-none-eabi -mcpu=cortex-m0plus -mthumb -ffreestanding \
	-fno-stack-protector -ffunction-sections -fdata-sections -Wall -Wextra -Werror -Os -Isrc
.PHONY: rp2040 check-rp2040
rp2040: $(RP_DIR)/eidolon-pico-ram.uf2

$(RP_DIR)/eidolon.elf: ports/rp2040/start.S ports/rp2040/pico.c ports/rp2040/ram.ld src/trial_hash.c src/hash.h Makefile
	mkdir -p "$(@D)"
	$(CLANG) $(RP_FLAGS) -c ports/rp2040/start.S -o "$(@D)/start.o"
	$(CLANG) $(RP_FLAGS) -c ports/rp2040/pico.c -o "$(@D)/pico.o"
	$(CLANG) $(RP_FLAGS) -c src/trial_hash.c -o "$(@D)/hash.o"
	$(ARM_LD) --gc-sections --fatal-warnings --build-id=none -T ports/rp2040/ram.ld \
		-o "$@" "$(@D)/start.o" "$(@D)/pico.o" "$(@D)/hash.o"

$(RP_DIR)/eidolon-pico-ram.uf2: $(RP_DIR)/eidolon.elf ports/rp2040/elf2uf2.py
	$(PYTHON) ports/rp2040/elf2uf2.py "$<" "$@"

RP_EMULATOR ?= rp2040js
RP_BOOTROM ?=
check-rp2040: rp2040
	node ports/rp2040/check.cjs "$(RP_DIR)/eidolon-pico-ram.uf2" "$(RP_EMULATOR)" "$(RP_BOOTROM)"

# GP AM3358 (BeagleBone Black), direct ROM load into on-chip SRAM.
AM_DIR = $(OUT)/am3358
AM_FLAGS = --target=arm-none-eabi -mcpu=cortex-a8 -marm -mfloat-abi=soft \
	-ffreestanding -fno-stack-protector -ffunction-sections -fdata-sections -Wall -Wextra -Werror -Os -Isrc
.PHONY: am3358 check-am3358
am3358: $(AM_DIR)/MLO

$(AM_DIR)/eidolon.elf: ports/am3358/start.S ports/am3358/bone.c ports/am3358/ram.ld src/trial_hash.c src/hash.h Makefile
	mkdir -p "$(@D)"
	$(CLANG) $(AM_FLAGS) -c ports/am3358/start.S -o "$(@D)/start.o"
	$(CLANG) $(AM_FLAGS) -c ports/am3358/bone.c -o "$(@D)/bone.o"
	$(CLANG) $(AM_FLAGS) -c src/trial_hash.c -o "$(@D)/hash.o"
	$(ARM_LD) --gc-sections --fatal-warnings --build-id=none -T ports/am3358/ram.ld \
		-o "$@" "$(@D)/start.o" "$(@D)/bone.o" "$(@D)/hash.o"

$(AM_DIR)/MLO: $(AM_DIR)/eidolon.elf ports/am3358/mlo.py
	$(PYTHON) ports/am3358/mlo.py "$<" "$@"

check-am3358: am3358
	$(PYTHON) ports/am3358/check.py "$(AM_DIR)/MLO"

# Nintendo AGB, ARM7TDMI cartridge entry and native 240x160 LCD.
AGB_DIR = $(OUT)/agb
AGB_FLAGS = --target=arm-none-eabi -mcpu=arm7tdmi -marm -mfloat-abi=soft \
	-ffreestanding -fno-stack-protector -ffunction-sections -fdata-sections -Wall -Wextra -Werror -Os -Isrc
.PHONY: agb check-agb
agb: $(AGB_DIR)/eidolon-agb.gba

$(AGB_DIR)/eidolon.elf: ports/agb/start.S ports/agb/lcd.c ports/agb/cart.ld src/trial_hash.c src/hash.h Makefile
	mkdir -p "$(@D)"
	$(CLANG) $(AGB_FLAGS) -c ports/agb/start.S -o "$(@D)/start.o"
	$(CLANG) $(AGB_FLAGS) -c ports/agb/lcd.c -o "$(@D)/lcd.o"
	$(CLANG) $(AGB_FLAGS) -c src/trial_hash.c -o "$(@D)/hash.o"
	$(ARM_LD) --gc-sections --fatal-warnings --build-id=none -T ports/agb/cart.ld \
		-o "$@" "$(@D)/start.o" "$(@D)/lcd.o" "$(@D)/hash.o"

$(AGB_DIR)/eidolon-agb.gba: $(AGB_DIR)/eidolon.elf ports/agb/cart.py ports/agb/logo.hex
	$(PYTHON) ports/agb/cart.py "$<" ports/agb/logo.hex "$@"

MGBA_CORE ?= /usr/lib/x86_64-linux-gnu/libretro/mgba_libretro.so
check-agb: agb
	$(PYTHON) ports/agb/check.py "$(MGBA_CORE)" "$(AGB_DIR)/eidolon-agb.gba" "$(AGB_DIR)"

include ports/fe310/target.mk
include ports/esp32c3/target.mk

.PHONY: rv32 check-rv32
rv32: fe310 esp32c3
check-rv32: check-fe310 check-esp32c3

include ports/jh7110/target.mk
include ports/serv/target.mk

.PHONY: riscv check-riscv
riscv: rv32 jh7110 serv
check-riscv: check-rv32 check-jh7110 check-serv

include ports/vax780/target.mk

include ports/b5500/target.mk

include ports/setun/target.mk

include ports/i8008/target.mk
include ports/z80/target.mk

.PHONY: eightbit check-eightbit
eightbit: i8008 z80
check-eightbit: check-i8008 check-z80

include portable/target.mk

# M22: generation composition on a separate, tagged Q35 test disk.
GEN_FLAGS = -DEIDOLON_TRIAL_SLOT=0 -DEIDOLON_GENERATIONS=1 -DEIDOLON_CPU_FIXTURE=1
$(eval $(call build_efi,generation-seed,0,5,src/trial.c src/trial_hash.c src/trial_wire.c src/generations.c src/watchdog.c $(PORT_COMMON) $(PORT_HEADERS),$(GEN_FLAGS),src/cpu_avx2.S))

$(OUT)/generation-selector/BOOTX64.EFI: src/trial_selector.c src/trial.c src/trial_wire.c src/trial_hash.c src/serial.c src/watchdog.c $(HEADERS) $(TRIAL_HEADERS) Makefile
	mkdir -p $(@D)
	set -e; for name in trial_selector trial trial_wire trial_hash serial watchdog; do $(CLANG) $(COMMON) -DEIDOLON_GENERATIONS=1 -c src/$$name.c -o $(@D)/$$name.obj; done
	$(PE_LINK) /subsystem:efi_application /entry:efi_main /machine:x64 /nodefaultlib /dynamicbase /timestamp:0 /out:$@ $(foreach n,trial_selector trial trial_wire trial_hash serial watchdog,$(@D)/$(n).obj)

.PHONY: generations check-generations
generations: $(OUT)/generation-selector/BOOTX64.EFI $(OUT)/generation-seed/BOOTX64.EFI
check-generations: generations
	$(PYTHON) tools/check_generations.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M23: evidence and recipes choose successors, independent of generation count.
RECIPE_FLAGS = $(GEN_FLAGS) -DEIDOLON_RECIPE_BOOT=1
$(OUT)/boot_recipes.h: knowledge/boot-recipes.json knowledge/ports.json knowledge/compile_boot_recipes.py
	mkdir -p $(@D)
	$(PYTHON) knowledge/compile_boot_recipes.py knowledge/boot-recipes.json knowledge/ports.json "$@" q35-x64

$(eval $(call build_efi,recipe-seed,0,5,src/trial.c src/trial_hash.c src/trial_wire.c src/generations.c src/watchdog.c src/recipe_loop.inc src/recipe.c src/recipe.h $(OUT)/boot_recipes.h $(PORT_COMMON) $(PORT_HEADERS),$(RECIPE_FLAGS),src/cpu_avx2.S))

$(OUT)/recovery_image.h: $(OUT)/boot/BOOTX64.EFI
	$(PYTHON) -c 'import pathlib,sys; b=pathlib.Path(sys.argv[1]).read_bytes(); pathlib.Path(sys.argv[2]).write_text("static const unsigned char recovery_image[] = {\n"+"".join(",".join(map(str,b[n:n+24]))+",\n" for n in range(0,len(b),24))+"};\n")' "$<" "$@"

$(OUT)/recipe-selector/BOOTX64.EFI: src/trial_selector.c src/trial.c src/trial_wire.c src/trial_hash.c src/serial.c src/watchdog.c $(HEADERS) $(TRIAL_HEADERS) $(OUT)/recovery_image.h Makefile
	mkdir -p $(@D)
	set -e; for name in trial_selector trial trial_wire trial_hash serial watchdog; do $(CLANG) $(COMMON) $(RECIPE_FLAGS) -I"$(OUT)" -c src/$$name.c -o $(@D)/$$name.obj; done
	$(PE_LINK) /subsystem:efi_application /entry:efi_main /machine:x64 /nodefaultlib /dynamicbase /timestamp:0 /out:$@ $(foreach n,trial_selector trial trial_wire trial_hash serial watchdog,$(@D)/$(n).obj)

.PHONY: recipes check-recipes
recipes: $(OUT)/recipe-selector/BOOTX64.EFI $(OUT)/recipe-seed/BOOTX64.EFI
check-recipes: recipes $(OUT)/host/check_recipe
	$(OUT)/host/check_recipe
	$(PYTHON) tools/check_recipes.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(OUT)/fe310_recipes.h: knowledge/boot-recipes.json knowledge/ports.json knowledge/compile_boot_recipes.py
	mkdir -p $(@D)
	$(PYTHON) knowledge/compile_boot_recipes.py knowledge/boot-recipes.json knowledge/ports.json "$@" fe310

$(OUT)/recipe-fe310/eidolon.elf: $(PORT_COMMON) $(PORT_HEADERS) $(OUT)/fe310_recipes.h src/recipe.c src/recipe.h ports/rv32/start.S ports/rv32/kernel.c ports/rv32/runtime.c ports/rv32/board.h ports/fe310/uart.c ports/fe310/xip.ld src/trial_hash.c src/hash.h Makefile
	mkdir -p "$(@D)"
	set -e; for f in ports/rv32/start.S ports/rv32/kernel.c ports/rv32/runtime.c ports/fe310/uart.c src/trial_hash.c src/recipe.c $(PORT_COMMON); do \
		name=$$(basename "$$f"); $(CLANG) $(FE310_CC_FLAGS) -Iportable -I"$(OUT)" -DEIDOLON_PORTABLE=1 -DEIDOLON_FE310_RECIPE=1 -c "$$f" -o "$(@D)/$${name%.*}.o"; done
	$(RV32_LD) --no-relax --gc-sections --fatal-warnings --build-id=none -T ports/fe310/xip.ld -o "$@" $(addprefix $(@D)/,start.o kernel.o runtime.o uart.o trial_hash.o recipe.o vm.o demo.o)

.PHONY: check-fe310-recipes
check-fe310-recipes: $(OUT)/recipe-fe310/eidolon.elf
	$(PYTHON) tools/check_fe310_recipes.py "$(QEMU_FE310)" "$<"

$(OUT)/host/check_recipe: tests/check_recipe.c src/recipe.c src/recipe.h src/trial_hash.c src/hash.h
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -pedantic -O2 -Isrc tests/check_recipe.c src/recipe.c src/trial_hash.c -o "$@"

# M24: generate native XOR in the guest; fixed executable pool, distinct media.
NATIVE_FLAGS = $(RECIPE_FLAGS) -DEIDOLON_NATIVE_XOR=1
$(eval $(call build_efi,native-seed,0,5,src/trial.c src/trial_hash.c src/trial_wire.c src/generations.c src/watchdog.c src/recipe_loop.inc src/recipe.c src/recipe.h src/native_xor.c src/native_xor.h src/native_image.inc $(OUT)/boot_recipes.h $(PORT_COMMON) $(PORT_HEADERS),$(NATIVE_FLAGS),src/cpu_avx2.S))

$(OUT)/native-selector/BOOTX64.EFI: src/trial_selector.c src/trial.c src/trial_wire.c src/trial_hash.c src/serial.c src/watchdog.c $(HEADERS) $(TRIAL_HEADERS) $(OUT)/recovery_image.h Makefile
	mkdir -p $(@D)
	set -e; for name in trial_selector trial trial_wire trial_hash serial watchdog; do $(CLANG) $(COMMON) $(NATIVE_FLAGS) -I"$(OUT)" -c src/$$name.c -o $(@D)/$$name.obj; done
	$(PE_LINK) /subsystem:efi_application /entry:efi_main /machine:x64 /nodefaultlib /dynamicbase /timestamp:0 /out:$@ $(foreach n,trial_selector trial trial_wire trial_hash serial watchdog,$(@D)/$(n).obj)

.PHONY: native-xor check-native-xor
native-xor: $(OUT)/native-selector/BOOTX64.EFI $(OUT)/native-seed/BOOTX64.EFI
check-native-xor: native-xor
	$(PYTHON) tools/check_native_xor.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M25: portable pre-EBS discovery and bring-up media. No physical writes.
REMOVABLE = $(OUT)/removable
$(REMOVABLE)/EIDOLON.BIN $(OUT)/probe_data.h &: tools/make_probe_data.py
	mkdir -p "$(REMOVABLE)"
	$(PYTHON) tools/make_probe_data.py "$(REMOVABLE)/EIDOLON.BIN" "$(OUT)/probe_data.h"

$(REMOVABLE)/EFI/BOOT/BOOTX64.EFI: src/uefi_probe.c src/uefi_probe.h src/uefi_native.c src/probe_shell.c src/probe_shell.h src/probe_acpi.c src/probe_acpi.h src/x86_io.h src/uefi_native_entry.S src/efi.h src/trial_hash.c src/hash.h $(OUT)/probe_data.h Makefile
	mkdir -p "$(@D)"
	$(CLANG) $(COMMON) -DEIDOLON_SHA_X86 -I"$(OUT)" -c src/uefi_probe.c -o "$(@D)/probe.obj"
	$(CLANG) $(COMMON) -DEIDOLON_SHA_X86 -msha -c src/trial_hash.c -o "$(@D)/hash.obj"
	$(CLANG) $(COMMON) -c src/uefi_native.c -o "$(@D)/native.obj"
	$(CLANG) $(COMMON) -c src/probe_shell.c -o "$(@D)/shell.obj"
	$(CLANG) $(COMMON) -c src/probe_acpi.c -o "$(@D)/acpi.obj"
	$(CLANG) $(COMMON) -c src/uefi_native_entry.S -o "$(@D)/native_entry.obj"
	$(PE_LINK) /subsystem:efi_application /entry:efi_main /machine:x64 /nodefaultlib /dynamicbase /timestamp:0 /out:$@ "$(@D)/probe.obj" "$(@D)/hash.obj" "$(@D)/native.obj" "$(@D)/shell.obj" "$(@D)/acpi.obj" "$(@D)/native_entry.obj"
	rm -f "$(@D)/probe.obj" "$(@D)/hash.obj" "$(@D)/native.obj" "$(@D)/shell.obj" "$(@D)/acpi.obj" "$(@D)/native_entry.obj"

.PHONY: removable check-removable
removable: $(REMOVABLE)/EFI/BOOT/BOOTX64.EFI $(REMOVABLE)/EIDOLON.BIN
check-removable: removable
	$(PYTHON) tools/check_removable.py --build-dir "$(OUT)"

# M26 host-side tests are independent of OVMF and the PE toolchain.
.PHONY: check-probe-host
check-probe-host: $(OUT)/host/check_probe $(OUT)/host/check_probe_native
	$(OUT)/host/check_probe
	$(OUT)/host/check_probe_native

$(OUT)/host/check_probe: tests/check_probe.c src/probe_shell.c src/probe_shell.h src/probe_acpi.c src/probe_acpi.h src/efi.h Makefile
	mkdir -p "$(@D)"
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -pedantic -O2 -Isrc tests/check_probe.c src/probe_shell.c src/probe_acpi.c -o "$@"

$(OUT)/host/check_probe_native: tests/check_probe_native.c src/uefi_native.c src/i8042.h src/uefi_probe.h src/probe_shell.c src/probe_shell.h Makefile
	mkdir -p "$(@D)"
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -pedantic -O2 -Isrc tests/check_probe_native.c src/probe_shell.c -o "$@"

.PHONY: check-native-shell
check-native-shell: check-probe-host removable
	$(PYTHON) tools/check_removable.py --native-shell --build-dir "$(OUT)"

.PHONY: check-storage-sha
check-storage-sha: $(OUT)/host/check_storage_sha $(REMOVABLE)/EIDOLON.BIN
	$(OUT)/host/check_storage_sha "$(REMOVABLE)/EIDOLON.BIN"

$(OUT)/host/check_storage_sha: tests/check_storage_sha.c src/trial_hash.c src/hash.h $(OUT)/probe_data.h Makefile
	mkdir -p "$(@D)"
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -DEIDOLON_SHA_X86 -Isrc -I"$(OUT)" tests/check_storage_sha.c src/trial_hash.c -o "$@"

include ports/armvirt/target.mk

# M33: one disposable Q35 disk carries the boot pair and its named objects.
OBJECT_FLAGS = $(GEN_FLAGS) -DEIDOLON_OBJECT_BOOT=1
$(eval $(call build_efi,object-seed,0,5,src/trial.c src/trial_hash.c src/trial_wire.c src/generations.c src/watchdog.c src/object_store.c src/object_store.h src/nvme.c src/nvme.h $(PORT_COMMON) $(PORT_HEADERS),$(OBJECT_FLAGS),src/cpu_avx2.S))

$(OUT)/object-selector/BOOTX64.EFI: src/trial_selector.c src/trial.c src/trial_wire.c src/trial_hash.c src/serial.c src/watchdog.c src/object_store.c src/object_store.h $(HEADERS) $(TRIAL_HEADERS) Makefile
	mkdir -p $(@D)
	set -e; for name in trial_selector trial trial_wire trial_hash serial watchdog object_store; do $(CLANG) $(COMMON) $(OBJECT_FLAGS) -c src/$$name.c -o $(@D)/$$name.obj; done
	$(PE_LINK) /subsystem:efi_application /entry:efi_main /machine:x64 /nodefaultlib /dynamicbase /timestamp:0 /out:$@ $(foreach n,trial_selector trial trial_wire trial_hash serial watchdog object_store,$(@D)/$(n).obj)

.PHONY: objects check-objects
objects: $(OUT)/object-selector/BOOTX64.EFI $(OUT)/object-seed/BOOTX64.EFI
check-objects: objects
	$(PYTHON) tools/check_objects.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-objects-nvme
check-objects-nvme: objects
	$(PYTHON) tools/check_objects.py --machine "$(MACHINE)" --build-dir "$(OUT)" --transport nvme

.PHONY: check-object-wire
check-object-wire: $(OUT)/host/check_objects
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_objects
$(OUT)/host/check_objects: tests/check_objects.c src/object_store.c src/object_store.h src/trial_hash.c src/hash.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -Isrc tests/check_objects.c src/object_store.c src/trial_hash.c -o $@

# M34: mount a separate preformatted native filesystem after firmware exit.
FS_SOURCES = src/efs.c src/efs.h src/efs_fixture.c src/nvme.c src/nvme.h src/trial_hash.c src/hash.h
# M98: kernel clocks and entropy, only in images that run the guest kernel.
# Kept out of FS_SOURCES so size-bounded images such as bootfs do not grow.
# probe_acpi.c here also makes the seed read the FADT century index.
TIME_SOURCES = src/clock.c src/clock.h src/entropy.c src/entropy.h src/probe_acpi.c src/probe_acpi.h
# Wave 1: the kernel log ring and the local console (framebuffer text and
# PS/2 keyboard). display.c here also makes the seed record the GOP mode.
CONSOLE_SOURCES = src/log.c src/log.h src/console.c src/console.h src/display.c src/display.h \
	src/fb_console.c src/fb_console.h src/console_font.h src/keyboard.c src/keyboard.h src/i8042.h \
	src/ioapic.c src/ioapic.h src/settings.c src/settings.h src/crash_policy.h src/hpet.c src/hpet.h
CONSOLE_SOURCES += src/usb_keyboard.c src/usb_keyboard.h src/usb_boot_keys.c src/usb_boot_keys.h
TIME_SOURCES += $(CONSOLE_SOURCES) $(ECAM_SOURCES)
$(eval $(call build_efi,efs-edit,0,1,$(FS_SOURCES),-DEIDOLON_NATIVE_FS=1 -DEIDOLON_FS_OP=1))
$(eval $(call build_efi,efs-reopen,0,1,$(FS_SOURCES),-DEIDOLON_NATIVE_FS=1 -DEIDOLON_FS_OP=0))
$(eval $(call build_efi,efs-cut,0,1,$(FS_SOURCES),-DEIDOLON_NATIVE_FS=1 -DEIDOLON_FS_OP=2))
$(eval $(call build_efi,efs-discard,0,1,$(FS_SOURCES),-DEIDOLON_NATIVE_FS=1 -DEIDOLON_FS_OP=3))

.PHONY: check-efs efs check-efs-host
efs: $(foreach v,edit reopen cut discard,$(OUT)/efs-$(v)/BOOTX64.EFI)
check-efs: efs check-efs-host check-efs-scale
	$(PYTHON) tools/model_efs_commit.py
	$(PYTHON) tools/check_efs.py --machine "$(MACHINE)" --build-dir "$(OUT)"
check-efs-host: $(OUT)/host/check_efs $(OUT)/host/efs-recover $(OUT)/host/check_efs_crash
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_efs "$(OUT)/host/efs-namespace.raw" "$(OUT)/host/efs-quarantined.raw" "$(OUT)/host/efs-times.raw"
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_efs_crash
	$(PYTHON) tools/check_efs_namespace.py "$(OUT)/host/efs-namespace.raw"
	$(PYTHON) tools/check_efs_times.py "$(OUT)/host/efs-times.raw"
	$(PYTHON) tools/check_efs_recover.py "$(OUT)/host/efs-recover" "$(OUT)/host/efs-quarantined.raw"
# Lifts the namespace recovery quarantine on a raw image without hand-editing.
$(OUT)/host/efs-recover: tools/efs_recover.c src/efs.c src/efs.h src/trial_hash.c src/hash.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Isrc tools/efs_recover.c src/efs.c src/trial_hash.c -o $@
$(OUT)/host/check_efs_crash: tests/check_efs_crash.c src/efs.c src/efs.h src/trial_hash.c src/hash.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_efs_crash.c src/efs.c src/trial_hash.c -o $@
$(OUT)/host/check_efs: tests/check_efs.c src/efs.c src/efs.h src/trial_hash.c src/hash.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -Isrc tests/check_efs.c src/efs.c src/trial_hash.c -o $@

# L6 tree-structured metadata at scale: capacity, publication cost proportional
# to tree depth, a 256 MiB stream, both source trees in one volume, and a
# metadata fuzzer. FUZZ_SEED and FUZZ_VALID select one CI shard.
LUB_REPO ?= ../lub
FUZZ_SEED ?= 1
FUZZ_VALID ?= 20000
.PHONY: check-efs-scale check-efs-trees check-efs-fuzz
check-efs-scale: $(OUT)/host/check_efs_scale
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_efs_scale
check-efs-trees: $(OUT)/host/efs-read-all
	$(PYTHON) tools/check_efs_trees.py --lub "$(LUB_REPO)" --reader $(OUT)/host/efs-read-all
check-efs-fuzz: $(OUT)/host/fuzz_efs
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/fuzz_efs $(FUZZ_VALID) $(FUZZ_SEED)
$(OUT)/host/check_efs_scale: tests/check_efs_scale.c src/efs.c src/efs.h src/trial_hash.c src/hash.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -Isrc tests/check_efs_scale.c src/efs.c src/trial_hash.c -o $@
$(OUT)/host/efs-read-all: tests/efs_read_all.c src/efs.c src/efs.h src/trial_hash.c src/hash.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -Isrc tests/efs_read_all.c src/efs.c src/trial_hash.c -o $@
$(OUT)/host/fuzz_efs: tests/fuzz_efs.c src/efs.c src/efs.h src/trial_hash.c src/hash.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -Isrc tests/fuzz_efs.c src/efs.c src/trial_hash.c -o $@

# L7: the machine contract ring 3 sees (replay R0) and per-thread vector
# state; J7's Lub XOR variants through the build handoff (needs LUB_REPO).
.PHONY: check-guest-machine-contract check-guest-j7-handoff check-workbench check-guest-replay-invariants check-guest-record check-guest-replay check-guest-launch-rates check-guest-replay-gate
check-guest-machine-contract: $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest/launch-user.elf
	$(PYTHON) tools/check_guest_machine_contract.py --machine "$(MACHINE)" --build-dir "$(OUT)"
check-guest-record: $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest/launch-user.elf
	$(PYTHON) tools/check_guest_record.py --machine "$(MACHINE)" --build-dir "$(OUT)"
check-guest-replay: $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest-native-source/BOOTX64.EFI $(OUT)/guest/launch-user.elf $(OUT)/guest/launch-changed.elf $(OUT)/guest/launch-relaid.elf
	$(PYTHON) tools/check_guest_replay.py --machine "$(MACHINE)" --build-dir "$(OUT)"
# Replay R3: every stored-program case recorded and replayed exactly.
check-guest-replay-gate: $(OUT)/guest-native-launch/BOOTX64.EFI $(OUT)/guest-native-source/BOOTX64.EFI $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest/launch-user.elf $(OUT)/guest/launch-statics.elf
	$(PYTHON) tools/check_guest_launch.py --machine "$(MACHINE)" --build-dir "$(OUT)" --replay
	$(PYTHON) tools/check_guest_launch.py --machine "$(MACHINE)" --build-dir "$(OUT)" --image guest-native-source --replay
	@set -e; for n in 1 2 4; do \
	  $(PYTHON) tools/check_guest_launch.py --machine "$(MACHINE)" --build-dir "$(OUT)" --image guest-native-smp-probe --smp $$n --replay; \
	done
	$(PYTHON) tests/check_guest_stored_batch.py --machine "$(MACHINE)" --build-dir "$(OUT)"
check-guest-launch-rates: $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest-native-source/BOOTX64.EFI $(OUT)/guest/launch-user.elf
	$(PYTHON) tools/check_guest_launch_rates.py --machine "$(MACHINE)" --build-dir "$(OUT)"
check-guest-replay-invariants: $(OUT)/guest-native-replay-check/BOOTX64.EFI $(OUT)/guest/launch-user.elf
	$(PYTHON) tools/check_guest_replay_invariants.py --machine "$(MACHINE)" --build-dir "$(OUT)"
check-workbench: $(OUT)/guest-workbench/BOOTX64.EFI
	$(PYTHON) tests/check_workbench.py --lub "$(LUB_REPO)" --build-dir "$(OUT)"
check-guest-j7-handoff: $(OUT)/guest-build-handoff/BOOTX64.EFI
	$(PYTHON) tests/check_guest_j7_handoff.py --machine "$(MACHINE)" --build-dir "$(OUT)" --lub "$(LUB_REPO)"

# M35 scoped worker and streaming test profile, native NVMe and host IPC.
EFS_SERVICE = src/efs_service.c src/efs_service.h src/efs_service_internal.h src/efs_worker.c src/efs_worker.h src/efs_worker_demo.c src/efs_worker_demo.h
EFS_WORKER = $(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(EFS_SERVICE) src/efs_worker_fixture.c
$(eval $(call build_efi,efs-worker,0,1,$(EFS_WORKER),-DEIDOLON_NATIVE_FS=1 -DEIDOLON_FS_OP=4))
$(eval $(call build_efi,efs-worker-reopen,0,1,$(EFS_WORKER),-DEIDOLON_NATIVE_FS=1 -DEIDOLON_FS_OP=5))
$(eval $(call build_efi,efs-worker-cut,0,1,$(EFS_WORKER),-DEIDOLON_NATIVE_FS=1 -DEIDOLON_FS_OP=6))
efs: $(foreach v,worker worker-reopen worker-cut,$(OUT)/efs-$(v)/BOOTX64.EFI)

.PHONY: check-efs-worker
check-efs-worker: $(OUT)/host/check_efs_worker
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_efs_worker
$(OUT)/host/check_efs_worker: tests/check_efs_worker.c src/efs.c src/efs.h src/trial_hash.c src/hash.h $(EFS_SERVICE) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -Isrc tests/check_efs_worker.c src/efs.c src/trial_hash.c $(filter %.c,$(EFS_SERVICE)) -o $@
check-efs: check-efs-worker

# M36: exact OS/pinned-FS trial pairs, two namespaces on the same Q35 NVMe.
BOOTFS_KERNEL = $(filter-out src/efs_fixture.c,$(FS_SOURCES)) src/bootfs.h src/bootfs_wire.c src/bootfs_run.c src/trial.c src/trial_wire.c src/watchdog.c src/clock.c src/clock.h src/entropy.c src/entropy.h src/probe_acpi.c src/probe_acpi.h $(PORT_COMMON) $(PORT_HEADERS)
# The trial slot holds at most 64 KiB (TW_IMAGE_SECTORS). Per-function and
# per-object sections let lld-link's default /OPT:REF drop the EidolonFS code
# this kernel never calls; -Oz then favours size over speed, which costs
# nothing measurable on a boot path that hashes one 64 KiB image.
BOOTFS_FLAGS = -Oz -ffunction-sections -fdata-sections -DEIDOLON_BOOTFS=1 -DEIDOLON_NATIVE_FS=1 -DEIDOLON_TRIAL_SLOT=0
$(eval $(call build_efi,bootfs-old,0,1,$(BOOTFS_KERNEL),$(BOOTFS_FLAGS) -DEIDOLON_OS_BUILD=1))
$(eval $(call build_efi,bootfs-new,0,1,$(BOOTFS_KERNEL),$(BOOTFS_FLAGS) -DEIDOLON_OS_BUILD=2))
BOOTFS_SEL = trial_selector trial trial_wire trial_hash serial watchdog efs bootfs_wire
$(OUT)/bootfs-selector/BOOTX64.EFI: $(foreach n,$(BOOTFS_SEL),src/$(n).c) src/bootfs.h src/bootfs_efi.inc src/efs.h $(HEADERS) $(TRIAL_HEADERS) Makefile
	mkdir -p $(@D)
	set -e; for name in $(BOOTFS_SEL); do $(CLANG) $(COMMON) -DEIDOLON_BOOTFS=1 -c src/$$name.c -o $(@D)/$$name.obj; done
	$(PE_LINK) /subsystem:efi_application /entry:efi_main /machine:x64 /nodefaultlib /dynamicbase /timestamp:0 /out:$@ $(foreach n,$(BOOTFS_SEL),$(@D)/$(n).obj)

.PHONY: bootfs check-bootfs
bootfs: $(foreach v,old new selector,$(OUT)/bootfs-$(v)/BOOTX64.EFI)
check-bootfs: bootfs $(OUT)/host/check_pins $(OUT)/host/efs-recover
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_pins
	$(PYTHON) tools/check_bootfs.py --machine "$(MACHINE)" --build-dir "$(OUT)"
$(OUT)/host/check_pins: tests/check_pins.c src/efs.c src/efs.h src/trial_hash.c src/hash.h src/efs_service.c src/efs_service.h src/efs_service_internal.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -Isrc tests/check_pins.c src/efs.c src/trial_hash.c src/efs_service.c -o $@

.PHONY: check-pin-recycle
check-pin-recycle: bootfs $(OUT)/host/check_pins
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_pins
	$(PYTHON) tools/check_recycle.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M38: host-only Luau interpreter over the scoped EidolonFS controller.
LUAU_DIR ?= ../.eidolon-toolchain/luau-0.748
HOST_CXX ?= c++
LUAU_PARTS = compiler ast bytecode vm common
LUAU_LIBS = $(foreach part,$(LUAU_PARTS),$(LUAU_DIR)/build/release/libluau$(part).a)
EID_C = shell/eid.c shell/eid_dispatch.c src/efs.c src/efs_service.c src/trial_hash.c
EID_H = shell/eid_ipc.h shell/eid_dispatch.h src/efs.h src/efs_service.h src/efs_service_internal.h src/hash.h

.PHONY: eid check-eid
eid: $(OUT)/host/eid
$(OUT)/host/eid: $(EID_H) $(foreach f,$(EID_C),$(OUT)/host/eid-$(notdir $(f:.c=.o))) $(OUT)/host/eid-luau.o
	$(HOST_CXX) -o "$@" $(filter %.o,$^) $(LUAU_LIBS)
define build_eid_c
$(OUT)/host/eid-$(notdir $(1:.c=.o)): $(1) $(EID_H) Makefile
	mkdir -p $$(@D)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -Isrc -Ishell -c "$$<" -o "$$@"
endef
$(foreach f,$(EID_C),$(eval $(call build_eid_c,$(f))))
$(OUT)/host/eid-luau.o: shell/eid_luau.cpp $(EID_H) Makefile
	mkdir -p $(@D)
	@test -f "$(LUAU_DIR)/VM/include/lua.h" || { echo "Luau source missing; see docs/history/eidolon-shell-m38.md" >&2; exit 1; }
	+$(MAKE) -C "$(LUAU_DIR)" config=release $(foreach part,$(LUAU_PARTS),build/release/libluau$(part).a)
	$(HOST_CXX) -std=c++17 -O2 -Wall -Wextra -Werror -I"$(LUAU_DIR)/VM/include" -I"$(LUAU_DIR)/Compiler/include" -c "$<" -o "$@"
check-eid: eid
	$(PYTHON) tools/check_eid.py --eid "$(OUT)/host/eid"

.PHONY: check-eid-qemu
$(eval $(call build_efi,efs-shell-read,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) src/efs_shell_fixture.c,-DEIDOLON_NATIVE_FS=1))
check-eid-qemu: eid $(OUT)/efs-shell-read/BOOTX64.EFI
	$(PYTHON) tools/check_eid.py --eid "$(OUT)/host/eid" --qemu-machine "$(MACHINE)" --build-dir "$(OUT)"

# M39: isolated serial guest worker, native NVMe controller, no guest VM yet.
GUEST_HEADERS = guest/console_invisible.h guest/byte_ops.h guest/guest_abi.h guest/runtime.h guest/launch.h guest/job_table.h guest/model_link.h guest/tool_link.h shell/eid_dispatch.h shell/eid_ipc.h src/efs_service.h src/efs_service_internal.h src/lifecycle.h
GUEST_ELF_LINK ?= ld.lld
$(OUT)/guest/worker.bin: guest/user_entry.c guest/worker.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fpie -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror -c guest/user_entry.c -o $(@D)/user.o
	$(GUEST_ELF_LINK) -T guest/worker.ld --oformat=binary --no-undefined $(@D)/user.o -o "$@"

define build_guest_asm
$(OUT)/guest/$(1).obj: guest/$(1).S $(OUT)/guest/worker.bin Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DGU_FLAT_FILE=\"$(OUT)/guest/worker.bin\" -c "$$<" -o "$$@"
endef
$(foreach f,guest_enter worker_blob,$(eval $(call build_guest_asm,$(f))))
$(eval $(call build_efi,guest-worker,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c shell/eid_dispatch.c src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/guest_enter.obj $(OUT)/guest/worker_blob.obj,-DEIDOLON_NATIVE_FS=1))

.PHONY: guest-worker check-guest-worker
guest-worker: $(OUT)/guest-worker/BOOTX64.EFI
check-guest-worker: guest-worker
	$(PYTHON) tools/check_guest_worker.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M40: pinned static C++/Luau runtime, loaded by Eidolon (no guest Linux kernel).
GUEST_RT_DEBUG ?= 0
GUEST_RT_PROBE ?= 0
GUEST_LUAU_ELF ?= $(OUT)/guest/luau.elf
GUEST_PKG_TEST ?= 0
LUAU_GUEST_VM = $(LUAU_DIR)/build/eid-guest/libluauvm.a
$(OUT)/guest/luau.elf: shell/eid_luau.cpp shell/eid_luau_packages.inl shell/eid_package_limits.h guest/personality_probe.h $(GUEST_HEADERS) $(OUT)/host/eid-luau.o Makefile
	mkdir -p $(@D)
	$(HOST_CXX) -std=c++17 -O2 -Wall -Wextra -Werror -DEID_GUEST_LUAU -DEIDOLON_RT_PROBE=$(GUEST_RT_PROBE) -I"$(LUAU_DIR)/VM/include" -I"$(LUAU_DIR)/Compiler/include" -c "$<" -o $(@D)/luau-user.o
	+$(MAKE) -C "$(LUAU_DIR)" config=release BUILD=build/eid-guest nativelj=1 build/eid-guest/libluauvm.a
	$(HOST_CXX) -static -no-pie -Wl,-Ttext-segment=0x60000000,--build-id=none,--eh-frame-hdr,--strip-all -o "$@" $(@D)/luau-user.o $(filter-out %libluauvm.a %libluaucommon.a,$(LUAU_LIBS)) $(LUAU_GUEST_VM) $(LUAU_DIR)/build/release/libluaucommon.a
$(OUT)/guest/luau-enter.obj: guest/guest_enter.S Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-unknown-windows-msvc -DEIDOLON_GUEST_LUAU -c "$<" -o "$@"
$(OUT)/guest/luau-blob.obj: guest/worker_blob.S $(GUEST_LUAU_ELF) Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DGU_FLAT_FILE=\"$(GUEST_LUAU_ELF)\" -c "$<" -o "$@"
# M50: the compatibility personality is built as its own CPL3 RX blob.
$(OUT)/guest/personality-linux.bin: guest/personality_linux.c guest/runtime.h $(GUEST_HEADERS) guest/worker.ld Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fpie -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror -DEIDOLON_RT_DEBUG=$(GUEST_RT_DEBUG) -c "$<" -o $(@:.bin=.o)
	$(GUEST_ELF_LINK) -T guest/worker.ld --oformat=binary --no-undefined $(@:.bin=.o) -o "$@"
$(OUT)/guest/personality-blob.obj: guest/personality_blob.S $(OUT)/guest/personality-linux.bin Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DGU_PERSONALITY_FILE=\"$(OUT)/guest/personality-linux.bin\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-luau,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/luau-blob.obj $(OUT)/guest/personality-blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_PKG_TEST=$(GUEST_PKG_TEST)))
.PHONY: guest-luau check-guest-luau
guest-luau: $(OUT)/guest-luau/BOOTX64.EFI
check-guest-luau: guest-luau
	$(PYTHON) tools/check_guest_luau.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-packages
check-guest-packages: guest-luau
	$(PYTHON) tools/check_guest_packages.py --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--power-cut)

.PHONY: check-guest-package-health
check-guest-package-health: guest-luau
	$(PYTHON) tools/check_guest_package_health.py --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--power-cut)

# M44: resident storage endpoint, surviving client, interchangeable ring-3 broker.
$(OUT)/guest/broker-%.bin: guest/broker_user.c guest/broker.h guest/worker.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fpie -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror -DB_USER -DB_IMAGE=$* -c "$<" -o $(@:.bin=.o)
	$(GUEST_ELF_LINK) -T guest/worker.ld --oformat=binary --no-undefined $(@:.bin=.o) -o "$@"
$(OUT)/guest/broker_blobs.obj: guest/broker_blobs.S $(foreach i,0 1 2 3,$(OUT)/guest/broker-$(i).bin) Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DB_CLIENT=\"$(OUT)/guest/broker-0.bin\" -DB_FIRST=\"$(OUT)/guest/broker-1.bin\" -DB_NEXT=\"$(OUT)/guest/broker-2.bin\" -DB_BAD=\"$(OUT)/guest/broker-3.bin\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-broker,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/broker.c guest/broker.h $(GUEST_HEADERS) $(OUT)/guest/guest_enter.obj $(OUT)/guest/broker_blobs.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_BROKER=1))
.PHONY: guest-broker check-guest-broker
guest-broker: $(OUT)/guest-broker/BOOTX64.EFI
check-guest-broker: guest-broker
	$(PYTHON) tools/check_guest_broker.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M45 preserves M44 as a separate counter fixture.
$(OUT)/guest/broker-file-0.bin: guest/broker_user.c guest/broker.h guest/worker.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fpie -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror -DB_USER -DB_IMAGE=0 -DB_FILES=1 -c "$<" -o $(@:.bin=.o)
	$(GUEST_ELF_LINK) -T guest/worker.ld --oformat=binary --no-undefined $(@:.bin=.o) -o "$@"
$(OUT)/guest/broker_file_blobs.obj: guest/broker_blobs.S $(OUT)/guest/broker-file-0.bin $(foreach i,1 2 3,$(OUT)/guest/broker-$(i).bin) Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DB_CLIENT=\"$(OUT)/guest/broker-file-0.bin\" -DB_FIRST=\"$(OUT)/guest/broker-1.bin\" -DB_NEXT=\"$(OUT)/guest/broker-2.bin\" -DB_BAD=\"$(OUT)/guest/broker-3.bin\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-broker-files,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/broker.c guest/broker_files.c guest/broker_files.h guest/broker.h $(GUEST_HEADERS) $(OUT)/guest/guest_enter.obj $(OUT)/guest/broker_file_blobs.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_BROKER=1 -DEIDOLON_BROKER_FILES=1))
.PHONY: guest-broker-files check-guest-broker-files
guest-broker-files: $(OUT)/guest-broker-files/BOOTX64.EFI
check-guest-broker-files: guest-broker-files
	$(PYTHON) tools/check_guest_broker_files.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M46: interleaved ring-3 clients, resident-bound scopes and durable identities.
$(OUT)/guest/broker-multi-0.bin: guest/broker_user.c guest/broker.h guest/worker.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fpie -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror -DB_USER -DB_IMAGE=0 -DB_FILES=1 -DB_MULTI=1 -c "$<" -o $(@:.bin=.o)
	$(GUEST_ELF_LINK) -T guest/worker.ld --oformat=binary --no-undefined $(@:.bin=.o) -o "$@"
$(OUT)/guest/broker_multi_blobs.obj: guest/broker_blobs.S $(OUT)/guest/broker-multi-0.bin $(foreach i,1 2 3,$(OUT)/guest/broker-$(i).bin) Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DB_CLIENT=\"$(OUT)/guest/broker-multi-0.bin\" -DB_FIRST=\"$(OUT)/guest/broker-1.bin\" -DB_NEXT=\"$(OUT)/guest/broker-2.bin\" -DB_BAD=\"$(OUT)/guest/broker-3.bin\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-broker-multi,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/broker.c guest/broker_files.c guest/broker_files.h guest/broker.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h guest/backing_spans.c guest/backing_spans.h $(GUEST_HEADERS) $(OUT)/guest/guest_enter.obj $(OUT)/guest/broker_multi_blobs.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_BROKER=1 -DEIDOLON_BROKER_FILES=1 -DEIDOLON_BROKER_MULTI=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_BROKER_CLIENT_LEASES=1))
.PHONY: guest-broker-multi check-guest-broker-multi
guest-broker-multi: $(OUT)/guest-broker-multi/BOOTX64.EFI
check-guest-broker-multi: guest-broker-multi
	$(PYTHON) tools/check_guest_broker_multi.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# The resident broker may also be built without its standalone clients.
$(OUT)/guest/broker-service-only.obj: guest/broker.c guest/broker.h guest/broker_files.h guest/frame_pool.h $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) $(COMMON) -DEIDOLON_NATIVE_FS=1 -DEIDOLON_BROKER=1 -DEIDOLON_BROKER_FILES=1 -DEIDOLON_BROKER_MULTI=1 -DEIDOLON_BROKER_CLIENT_LEASES=1 -DEIDOLON_BROKER_SERVICE_ONLY=1 -c "$<" -o "$@"

.PHONY: check-broker-service-object
check-broker-service-object: $(OUT)/guest/broker-service-only.obj
	@nm "$<" | grep -q ' T b_service_start$$'
	@nm "$<" | grep -q ' T b_service_request$$'
	@! nm "$<" | grep -Eq '(gu_blob_(start|end)| T b_run| U b_line)'
	@echo 'Broker service object: resident entry points without standalone console or client blob PASS'

# M63 test-only block flush faults; never linked into normal broker images.
$(eval $(call build_efi,guest-broker-flush,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/broker.c guest/broker_files.c guest/broker_files.h guest/broker.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h guest/backing_spans.c guest/backing_spans.h $(GUEST_HEADERS) $(OUT)/guest/guest_enter.obj $(OUT)/guest/broker_multi_blobs.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_BROKER=1 -DEIDOLON_BROKER_FILES=1 -DEIDOLON_BROKER_MULTI=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_BROKER_CLIENT_LEASES=1 -DEIDOLON_BROKER_FLUSH_FIXTURE=2))
$(eval $(call build_efi,guest-broker-prepare-flush,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/broker.c guest/broker_files.c guest/broker_files.h guest/broker.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h guest/backing_spans.c guest/backing_spans.h $(GUEST_HEADERS) $(OUT)/guest/guest_enter.obj $(OUT)/guest/broker_multi_blobs.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_BROKER=1 -DEIDOLON_BROKER_FILES=1 -DEIDOLON_BROKER_MULTI=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_BROKER_CLIENT_LEASES=1 -DEIDOLON_BROKER_FLUSH_FIXTURE=1))
.PHONY: check-guest-broker-flush
check-guest-broker-flush: guest-broker-multi $(OUT)/guest-broker-flush/BOOTX64.EFI $(OUT)/guest-broker-prepare-flush/BOOTX64.EFI
	$(PYTHON) tools/check_guest_broker_flush.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M72: withhold NVMe completions only in dedicated recovery test images.
define build_nvme_reset_fixture
$(call build_efi,guest-nvme-reset-$(1),0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/broker.c guest/broker_files.c guest/broker_files.h guest/broker.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h guest/backing_spans.c guest/backing_spans.h $(GUEST_HEADERS) $(OUT)/guest/guest_enter.obj $(OUT)/guest/broker_multi_blobs.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_BROKER=1 -DEIDOLON_BROKER_FILES=1 -DEIDOLON_BROKER_MULTI=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_BROKER_CLIENT_LEASES=1 -DEIDOLON_NVME_RESET_FIXTURE=$(2))
endef
$(eval $(call build_nvme_reset_fixture,early,1))
$(eval $(call build_nvme_reset_fixture,late,2))
$(eval $(call build_nvme_reset_fixture,offline,3))
$(eval $(call build_nvme_reset_fixture,gates,4))
$(eval $(call build_nvme_reset_fixture,volume,5))
$(eval $(call build_nvme_reset_fixture,pci,6))
.PHONY: check-guest-nvme-reset
check-guest-nvme-reset: guest-broker-multi $(foreach mode,early late offline gates volume pci,$(OUT)/guest-nvme-reset-$(mode)/BOOTX64.EFI)
	$(PYTHON) tools/check_guest_nvme_reset.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M47 prototype: hash-indexed raw package objects on unchanged EidolonFS.
$(eval $(call build_efi,guest-package-objects,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h shell/eid_object.c shell/eid_object.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/luau-blob.obj $(OUT)/guest/personality-blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_PKG_OBJECTS=1 -DEIDOLON_PKG_TEST=$(GUEST_PKG_TEST)))
.PHONY: guest-package-objects check-guest-package-objects
guest-package-objects: $(OUT)/guest-package-objects/BOOTX64.EFI
check-guest-package-objects: guest-package-objects
	$(PYTHON) tools/check_guest_package_objects.py --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--power-cut)


# M48: bounded object decoding in a separate CPL3 task.
$(OUT)/guest/object-codec.bin: guest/object_codec.c guest/object_codec.h guest/worker.ld Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fpie -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror -DEIDOLON_CODEC_TEST=$(GUEST_PKG_TEST) -c "$<" -o $(@:.bin=.o)
	$(GUEST_ELF_LINK) -T guest/worker.ld --oformat=binary --no-undefined $(@:.bin=.o) -o "$@"
$(OUT)/guest/object_codec_blob.obj: guest/object_codec_blob.S $(OUT)/guest/object-codec.bin Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DGU_CODEC_FILE=\"$(OUT)/guest/object-codec.bin\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-package-codecs,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h guest/object_codec.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h shell/eid_object.c shell/eid_object.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/luau-blob.obj $(OUT)/guest/personality-blob.obj $(OUT)/guest/object_codec_blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_PKG_OBJECTS=1 -DEIDOLON_PKG_CODECS=1 -DEIDOLON_PKG_TEST=$(GUEST_PKG_TEST)))
.PHONY: guest-package-codecs check-guest-package-codecs
guest-package-codecs: $(OUT)/guest-package-codecs/BOOTX64.EFI
check-guest-package-codecs: guest-package-codecs
	$(PYTHON) tools/check_guest_package_codecs.py --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--timer-test)
$(OUT)/host/object-codec.so: guest/object_codec.c guest/object_codec.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O2 -fPIC -shared -Wall -Wextra -Werror -DOC_HOST "$<" -o "$@"
check-guest-package-codecs: $(OUT)/host/object-codec.so


# M49: verified operator representation replacement and transient EFS read lease.
$(eval $(call build_efi,guest-package-recode,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h guest/object_codec.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h shell/eid_object.c shell/eid_object.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/luau-blob.obj $(OUT)/guest/personality-blob.obj $(OUT)/guest/object_codec_blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_PKG_OBJECTS=1 -DEIDOLON_PKG_CODECS=1 -DEIDOLON_PKG_RECODE=1 -DEIDOLON_PKG_TEST=$(GUEST_PKG_TEST)))
.PHONY: guest-package-recode check-guest-package-recode
guest-package-recode: $(OUT)/guest-package-recode/BOOTX64.EFI
check-guest-package-recode: guest-package-recode
	$(PYTHON) tools/check_guest_package_recode.py --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--power-cut)


.PHONY: check-guest-ring3
check-guest-ring3: guest-luau
	@test "$(GUEST_RT_PROBE):$(GUEST_RT_DEBUG)" = "1:1" || { echo "Set GUEST_RT_PROBE=1 GUEST_RT_DEBUG=1 using a dedicated OUT directory"; exit 1; }
	$(PYTHON) tools/check_guest_ring3.py --machine "$(MACHINE)" --build-dir "$(OUT)"


.PHONY: check-guest-ring3-legacy
check-guest-ring3-legacy: guest-luau
	@test "$(GUEST_LUAU_ELF)" != "$(OUT)/guest/luau.elf" || { echo "Set GUEST_LUAU_ELF to the original M40 fixture and use a dedicated OUT directory"; exit 1; }
	$(PYTHON) tools/check_guest_ring3.py --legacy-elf "$(GUEST_LUAU_ELF)" --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-package-modules
check-guest-package-modules: guest-package-recode
	$(PYTHON) tools/check_guest_package_modules.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-package-deps
check-guest-package-deps: guest-package-recode
	$(PYTHON) tools/check_guest_package_deps.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-package-inspect
check-guest-package-inspect: guest-package-recode
	$(PYTHON) tools/check_guest_package_inspect.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M54: explicit native executable ABI. No Linux personality is linked here.
GUEST_RT_REFERENCE ?= 0
$(OUT)/guest/native-user.elf: guest/native_user.c guest/native_user.h guest/native_probe.c guest/native_jump.S guest/native_user.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c guest/native_user.c -o $(@D)/native-user.o
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c guest/native_probe.c -o $(@D)/native-probe.o
	$(CLANG) --target=x86_64-none-elf -c guest/native_jump.S -o $(@D)/native-jump.o
	$(GUEST_ELF_LINK) -T guest/native_user.ld --build-id=none --no-undefined -z max-page-size=4096 $(@D)/native-user.o $(@D)/native-probe.o $(@D)/native-jump.o -o "$@"
$(OUT)/guest/native-blob.obj: guest/worker_blob.S $(OUT)/guest/native-user.elf Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DGU_FLAT_FILE=\"$(OUT)/guest/native-user.elf\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-native-abi,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 $(if $(filter 1,$(GUEST_RT_REFERENCE)),-DEIDOLON_RT_REF=1)))
# Exercise actual CPL3 exceptions and timer expiry with the native worker
# ownership hierarchy without adding test syscalls to the default image.
NATIVE_ABI_FRAME_SOURCES = guest/backing_spans.c guest/backing_spans.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h
$(eval $(call build_efi,guest-native-abi-demand,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h src/efs_service.c $(GUEST_HEADERS) $(NATIVE_ABI_FRAME_SOURCES) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_RT_DEMAND=1))
.PHONY: guest-native-abi check-guest-native-abi
guest-native-abi: $(OUT)/guest-native-abi/BOOTX64.EFI
check-guest-native-abi: guest-native-abi
	$(PYTHON) tools/check_guest_native_abi.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(OUT)/host/check_native_loader: tests/check_native_loader.c guest/runtime.c $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -DEIDOLON_GUEST_NATIVE=1 tests/check_native_loader.c guest/runtime.c -o "$@"
.PHONY: check-guest-native-bootstrap
check-guest-native-bootstrap: $(OUT)/guest/native-user.elf $(OUT)/host/check_native_loader
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_native_loader $(OUT)/guest/native-user.elf

# M107: a static ELF stored in EidolonFS runs under the start-up contract.
# The program is not embedded: it is read from the pinned file at run time.
$(OUT)/guest/launch-user.elf: guest/native_launch.c guest/native_user.c guest/native_user.h guest/native_jump.S guest/native_user.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c guest/native_launch.c -o $(@D)/launch-entry.o
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c guest/native_user.c -o $(@D)/launch-runtime.o
	$(CLANG) --target=x86_64-none-elf -c guest/native_jump.S -o $(@D)/launch-jump.o
	$(GUEST_ELF_LINK) -T guest/native_user.ld --build-id=none --no-undefined -z max-page-size=4096 $(@D)/launch-entry.o $(@D)/launch-runtime.o $(@D)/launch-jump.o -o "$@"
# Replay R2's rebuilt images: one call changed; the same program laid out
# at other addresses.
$(OUT)/guest/launch-changed.elf $(OUT)/guest/launch-relaid.elf: $(OUT)/guest/launch-%.elf: guest/native_launch.c guest/native_user.c guest/native_user.h guest/native_jump.S guest/native_user.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -DLAUNCH_REPLAY_$(shell echo $* | tr a-z A-Z)=1 -c guest/native_launch.c -o $(@D)/$*-entry.o
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c guest/native_user.c -o $(@D)/$*-runtime.o
	$(CLANG) --target=x86_64-none-elf -c guest/native_jump.S -o $(@D)/$*-jump.o
	$(GUEST_ELF_LINK) -T guest/native_user.ld --build-id=none --no-undefined -z max-page-size=4096 $(@D)/$*-entry.o $(@D)/$*-runtime.o $(@D)/$*-jump.o -o "$@"
$(eval $(call build_efi,guest-native-launch,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h src/efs_service.c $(GUEST_HEADERS) $(NATIVE_ABI_FRAME_SOURCES) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_RT_DEMAND=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_LAUNCH_TEST=1))
$(eval $(call build_efi,guest-model-link,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/model_link.inc guest/model_link.h guest/model_wire.h guest/guest_kernel.c guest/runtime.c guest/runtime.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h src/efs_service.c $(GUEST_HEADERS) $(NATIVE_ABI_FRAME_SOURCES) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_RT_DEMAND=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_MODEL_LINK=1))
$(eval $(call build_efi,guest-build-handoff,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) guest/build_handoff.h guest/build_handoff.inc $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h src/efs_service.c $(GUEST_HEADERS) $(NATIVE_ABI_FRAME_SOURCES) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_RT_DEMAND=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_BUILD_HANDOFF=1))
$(OUT)/host/check_native_launch: tests/check_native_launch.c guest/runtime.c $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -DEIDOLON_GUEST_NATIVE=1 tests/check_native_launch.c guest/runtime.c -o "$@"
.PHONY: check-guest-launch
# The launch fixture again, with 300 MiB of zero-filled statics.
$(OUT)/guest/launch-statics.elf: guest/native_launch.c guest/native_user.c guest/native_user.h guest/native_jump.S guest/native_user.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -DLAUNCH_STATICS_BYTES='(300u*1024*1024)' -c guest/native_launch.c -o $(@D)/statics-entry.o
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c guest/native_user.c -o $(@D)/statics-runtime.o
	$(CLANG) --target=x86_64-none-elf -c guest/native_jump.S -o $(@D)/statics-jump.o
	$(GUEST_ELF_LINK) -T guest/native_user.ld --build-id=none --no-undefined -z max-page-size=4096 $(@D)/statics-entry.o $(@D)/statics-runtime.o $(@D)/statics-jump.o -o "$@"

# Replay R4: the guard's fixtures, one image per set of instructions
# that read the machine (guest/guard_fixture.S).
GUARD_FIXTURES := $(OUT)/guest/guard-cpuid.elf $(OUT)/guest/guard-rand.elf $(OUT)/guest/guard-tsx.elf $(OUT)/guest/guard-overflow.elf $(OUT)/guest/guard-clean.elf $(OUT)/guest/guard-manyrand.elf $(OUT)/guest/guard-step.elf
guard_set = $(if $(filter cpuid,$(1)),1,$(if $(filter rand,$(1)),2,$(if $(filter tsx,$(1)),3,$(if $(filter clean,$(1)),5,$(if $(filter manyrand,$(1)),6,$(if $(filter step,$(1)),7,4))))))
$(GUARD_FIXTURES): $(OUT)/guest/guard-%.elf: guest/guard_fixture.c guest/guard_fixture.S guest/native_user.c guest/native_user.h guest/native_user.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -DGUARD_SET=$(call guard_set,$*) -c guest/guard_fixture.c -o $(@D)/guard-$*-entry.o
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c guest/native_user.c -o $(@D)/guard-$*-runtime.o
	$(CLANG) --target=x86_64-none-elf -DGUARD_SET=$(call guard_set,$*) -c guest/guard_fixture.S -o $(@D)/guard-$*-asm.o
	$(GUEST_ELF_LINK) -T guest/native_user.ld --build-id=none --no-undefined -z max-page-size=4096 $(@D)/guard-$*-entry.o $(@D)/guard-$*-runtime.o $(@D)/guard-$*-asm.o -o "$@"
.PHONY: check-guest-guard check-guest-guard-both check-guest-kvm-fault validate-kvm diagnose-kvm check-vcpu-profile-host
$(OUT)/host/check_vcpu_profile: tests/check_vcpu_profile.c guest/kernel_vcpu_profile.inc src/trial_hash.c src/hash.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_vcpu_profile.c src/trial_hash.c -o "$@"
check-vcpu-profile-host: $(OUT)/host/check_vcpu_profile
	$(OUT)/host/check_vcpu_profile
check-guest-guard: $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest-native-smp-inject/BOOTX64.EFI $(GUARD_FIXTURES) $(OUT)/guest/launch-user.elf
	$(PYTHON) tools/check_guest_guard.py --machine "$(MACHINE)" --build-dir "$(OUT)" --inject
# Replay R4.3: the guard-only kernel, then the default one, compared. On a
# machine that offers CPUID faulting: make check-guest-guard-both
# GUARD_ACCEL=kvm GUARD_CPU=host (docs/native-replay.md, "Native validation").
GUARD_ACCEL ?= tcg
GUARD_CPU ?= Haswell
# Replay R4.3, strict: under KVM the default kernel must turn CPUID faulting
# on and answer cpuid through it; a guard-only pass fails. KVM emulates the
# faulting for any guest vendor, so an AMD host can run it. This is KVM
# validation, not bare metal (docs/hardware-testing.md). validate-kvm runs
# it per CPU model and writes a report.
KVM_CPU ?= host
check-guest-kvm-fault: $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest-native-smp-guard/BOOTX64.EFI $(GUARD_FIXTURES) $(OUT)/guest/launch-user.elf
	$(PYTHON) tools/check_guest_guard.py --machine "$(MACHINE)" --build-dir "$(OUT)" --both --require-fault --accel kvm --cpu "$(KVM_CPU)"
diagnose-kvm:
	$(PYTHON) tools/kvm_diagnose.py --build-dir "$(abspath $(OUT))" --machine "$(MACHINE)"
validate-kvm:
	$(PYTHON) tools/kvm_validation.py --build-dir "$(abspath $(OUT))" --report-dir "$(abspath $(OUT))/validation" --machine "$(MACHINE)"
check-guest-guard-both: $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest-native-smp-guard/BOOTX64.EFI $(GUARD_FIXTURES) $(OUT)/guest/launch-user.elf
	$(PYTHON) tools/check_guest_guard.py --machine "$(MACHINE)" --build-dir "$(OUT)" --both --accel "$(GUARD_ACCEL)" --cpu "$(GUARD_CPU)"

check-guest-launch: $(OUT)/guest-native-launch/BOOTX64.EFI $(OUT)/guest-native-source/BOOTX64.EFI $(OUT)/guest/launch-user.elf $(OUT)/guest/launch-statics.elf $(OUT)/host/check_native_launch
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_native_launch
	$(PYTHON) tools/check_guest_launch.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_guest_launch.py --machine "$(MACHINE)" --build-dir "$(OUT)" --image guest-native-source

# M55: Luau VM as a genuinely native ELF; fixtures are compiled on the host.
M55_MUSL = $(OUT)/musl-1.2.6
M55_LUAU = $(OUT)/luau-0.748
M55_FLAGS = -O2 -U_FORTIFY_SOURCE -fno-builtin -fno-pie -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections -mno-red-zone -fno-ident
$(M55_MUSL)/lib/libc.a: vendor/musl-1.2.6.tar.gz vendor/SHA256SUMS Makefile
	@sha256sum --check vendor/SHA256SUMS
	mkdir -p "$(OUT)"
	tar -xf "$<" -C "$(OUT)"
	cd "$(M55_MUSL)" && ./configure --disable-shared CC="$(HOST_CC)" CFLAGS='-O2 -fno-stack-protector -ffunction-sections -fdata-sections -mno-red-zone'
	+$(MAKE) -C "$(M55_MUSL)" lib/libc.a
$(M55_LUAU)/.pinned: vendor/luau-0.748.tar.gz vendor/SHA256SUMS
	@sha256sum --check vendor/SHA256SUMS
	mkdir -p "$(OUT)"
	tar -xf "$<" -C "$(OUT)"
	touch "$@"
# The host shell (and through it the compatibility guest) reads LUAU_DIR.
# Unpack the pinned archive on demand rather than relying on an earlier target
# having done so, so each check builds the same way alone or in any order.
# When LUAU_DIR is this build's own pinned tree, reuse that single extraction.
# Otherwise fill a missing LUAU_DIR from the same verified archive, as
# docs/history/eidolon-shell-m38.md describes. An existing tree is never touched.
LUAU_SOURCE = $(LUAU_DIR)/VM/include/lua.h
ifeq ($(abspath $(LUAU_DIR)),$(abspath $(M55_LUAU)))
$(LUAU_SOURCE): | $(M55_LUAU)/.pinned
else
$(LUAU_SOURCE): | vendor/luau-0.748.tar.gz vendor/SHA256SUMS
	@sha256sum --check vendor/SHA256SUMS
	mkdir -p "$(LUAU_DIR)"
	tar -xf vendor/luau-0.748.tar.gz --strip-components=1 -C "$(LUAU_DIR)"
endif
$(OUT)/host/eid-luau.o: | $(LUAU_SOURCE)
$(OUT)/guest/native-vm.a: tools/build_native_luau_vm.py $(M55_LUAU)/.pinned
	$(PYTHON) "$<" --cxx "$(HOST_CXX)" --source "$(M55_LUAU)" --output "$@"
M55_HOST_LIBS = $(foreach part,compiler ast bytecode common,$(M55_LUAU)/build/release/libluau$(part).a)
$(OUT)/host/compile-luau-fixture: tools/compile_luau_fixture.cpp $(M55_LUAU)/.pinned Makefile
	mkdir -p $(@D)
	+$(MAKE) -C "$(M55_LUAU)" config=release $(foreach part,compiler ast bytecode common,build/release/libluau$(part).a)
	$(HOST_CXX) -std=c++17 -O2 -Wall -Wextra -Werror -I"$(M55_LUAU)/Compiler/include" "$<" -o "$@" $(M55_HOST_LIBS)
$(OUT)/guest/native-%.bc: guest/luau-fixtures/%.luau $(OUT)/host/compile-luau-fixture
	mkdir -p $(@D)
	$(OUT)/host/compile-luau-fixture "$<" "$@"
$(OUT)/guest/native-luau.elf: guest/native_luau.cpp guest/native_luau_integer.c guest/native_luau_lib.c src/clock.c src/clock.h guest/native_luau_jump.S guest/native_jump.S guest/native_luau_blob.S guest/native_user.c guest/native_user.h guest/native_luau.ld $(GUEST_HEADERS) $(OUT)/guest/native-vm.a $(M55_MUSL)/lib/libc.a $(foreach f,good fail spin oom,$(OUT)/guest/native-$(f).bc) Makefile
	$(HOST_CXX) -std=c++17 $(M55_FLAGS) -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-gnu-unique -I"$(M55_LUAU)/VM/include" -Wall -Wextra -Werror -c "$<" -o $(@D)/native-luau.o
	$(HOST_CC) -std=c11 $(M55_FLAGS) -ffreestanding -Wall -Wextra -Werror -I"$(M55_MUSL)/src/errno" -c guest/native_luau_lib.c -o $(@D)/native-luau-lib.o
	$(HOST_CC) -std=c11 $(M55_FLAGS) -ffreestanding -c guest/native_user.c -o $(@D)/native-luau-rt.o
	$(HOST_CC) -std=c11 $(M55_FLAGS) -ffreestanding -Wall -Wextra -Werror -c guest/native_luau_integer.c -o $(@D)/native-luau-integer.o
	$(CLANG) --target=x86_64-none-elf -c guest/native_luau_jump.S -o $(@D)/native-luau-jump.o
	$(CLANG) --target=x86_64-none-elf -DNL_GOOD=\"$(OUT)/guest/native-good.bc\" -DNL_FAIL=\"$(OUT)/guest/native-fail.bc\" -DNL_SPIN=\"$(OUT)/guest/native-spin.bc\" -DNL_OOM=\"$(OUT)/guest/native-oom.bc\" -c guest/native_luau_blob.S -o $(@D)/native-luau-fixtures.o
	$(GUEST_ELF_LINK) -T guest/native_luau.ld --gc-sections --build-id=none --no-undefined -z max-page-size=4096 --wrap=fwrite -Map=$(@D)/native-luau.map $(@D)/native-luau.o $(@D)/native-luau-lib.o $(@D)/native-luau-integer.o $(@D)/native-luau-rt.o $(@D)/native-luau-jump.o $(@D)/native-luau-fixtures.o $(@D)/native-vm.a $(M55_MUSL)/lib/libc.a -o "$@"
$(OUT)/guest/native-luau-blob.obj: guest/worker_blob.S $(OUT)/guest/native-luau.elf Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DGU_FLAT_FILE=\"$(OUT)/guest/native-luau.elf\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-native-luau,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-luau-blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1))
.PHONY: guest-native-luau check-guest-native-luau
guest-native-luau: $(OUT)/guest-native-luau/BOOTX64.EFI
check-guest-native-luau: guest-native-luau
	$(PYTHON) tools/check_guest_native_luau.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M56: in-guest source compilation, native VM, no compatibility personality.
# M96 bundles the exact M95 x86-64 GCC runtime inputs; never ask the
# host compiler to locate these static libraries.
M56_CXX_ARCHIVES := $(addprefix vendor/native-cxx-gcc14/,libstdc++.a libgcc_eh.a libgcc.a)
.PHONY: verify-native-cxx-runtime
verify-native-cxx-runtime:
	$(PYTHON) tools/check_native_cxx_archives.py vendor/native-cxx-gcc14.sha256 $(M56_CXX_ARCHIVES)
$(OUT)/guest/native-cc.a: tools/build_native_luau_compiler.py $(M55_LUAU)/.pinned
	$(PYTHON) "$<" --source "$(M55_LUAU)" --output "$@" --cxx "$(HOST_CXX)"
# Embed the same ordinary Luau module exercised by the editor's host tests.
.PHONY: check-editor-model
check-editor-model: $(OUT)/host/luau-compiler-oracle
	$(PYTHON) tests/check_editor_model.py "$<"

$(OUT)/guest/editor-source.h: shell/editor.luau Makefile
	@mkdir -p $(@D)
	$(PYTHON) -c 'import pathlib,sys; print("static constexpr unsigned char editor_source[] = {" + ",".join(map(str,pathlib.Path(sys.argv[1]).read_bytes())) + "};")' "$<" > "$@.tmp"
	mv "$@.tmp" "$@"
$(OUT)/guest/native-source.elf $(OUT)/guest/native-memory.elf $(OUT)/guest/native-demand.elf $(OUT)/guest/native-script.elf: guest/native_luau.cpp $(OUT)/guest/editor-source.h guest/conversation.h shell/eid_luau_packages.inl shell/eid_package_limits.h guest/native_luau_integer.c guest/native_luau_lib.c src/clock.c src/clock.h guest/native_cxx_platform.c guest/native_luau_jump.S guest/native_jump.S guest/native_user.c guest/native_user.h guest/native_luau_source.ld tools/normalize_native_elf.py tools/check_native_cxx_archives.py vendor/native-cxx-gcc14.sha256 $(M56_CXX_ARCHIVES) $(GUEST_HEADERS) $(OUT)/guest/native-vm.a $(OUT)/guest/native-cc.a $(M55_MUSL)/lib/libc.a Makefile | verify-native-cxx-runtime
	$(HOST_CXX) -std=c++17 $(filter-out -fno-unwind-tables -fno-asynchronous-unwind-tables,$(M55_FLAGS)) -fasynchronous-unwind-tables -fno-gnu-unique -fno-threadsafe-statics -DEID_NATIVE_SOURCE=1 -I"$(@D)" $(if $(filter native-script.elf,$(@F)),-DEID_NATIVE_STORED_SCRIPT=1) $(if $(filter native-memory.elf native-demand.elf,$(@F)),-DEID_NATIVE_MEMORY=1) $(if $(filter native-source.elf native-demand.elf native-script.elf,$(@F)),-DEID_NATIVE_DEMAND=1) -I"$(M55_LUAU)/VM/include" -I"$(M55_LUAU)/Compiler/include" -Wall -Wextra -Werror -c "$<" -o $(@:.elf=).o
	$(HOST_CC) -std=c11 $(M55_FLAGS) -ffreestanding -Wall -Wextra -Werror -I"$(M55_MUSL)/src/errno" -c guest/native_luau_lib.c -o $(@:.elf=)-lib.o
	$(HOST_CC) -std=c11 $(M55_FLAGS) -ffreestanding -Wall -Wextra -Werror -c guest/native_cxx_platform.c -o $(@:.elf=)-platform.o
	$(HOST_CC) -std=c11 $(M55_FLAGS) -ffreestanding -c guest/native_user.c -o $(@:.elf=)-rt.o
	$(HOST_CC) -std=c11 $(M55_FLAGS) -ffreestanding -Wall -Wextra -Werror -c guest/native_luau_integer.c -o $(@:.elf=)-integer.o
	$(CLANG) --target=x86_64-none-elf -c guest/native_luau_jump.S -o $(@:.elf=)-jump.o
	$(GUEST_ELF_LINK) -T guest/native_luau_source.ld --no-gnu-unique --eh-frame-hdr --gc-sections --build-id=none --no-undefined -z max-page-size=4096 --wrap=fwrite -Map=$(@:.elf=).map $(@:.elf=).o $(@:.elf=)-lib.o $(@:.elf=)-integer.o $(@:.elf=)-platform.o $(@:.elf=)-rt.o $(@:.elf=)-jump.o --start-group $(@D)/native-vm.a $(@D)/native-cc.a $(M56_CXX_ARCHIVES) $(M55_MUSL)/lib/libc.a --end-group -o "$@.tmp"
	$(PYTHON) tools/normalize_native_elf.py "$@.tmp"
	mv "$@.tmp" "$@"
$(OUT)/guest/native-source-blob.obj: guest/worker_blob.S $(OUT)/guest/native-source.elf Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DGU_FLAT_FILE=\"$(OUT)/guest/native-source.elf\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-native-direct,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h guest/backing_spans.c guest/backing_spans.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h guest/object_codec.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h shell/eid_object.c shell/eid_object.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-source-blob.obj $(OUT)/guest/object_codec_blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 -DEIDOLON_GUEST_NATIVE_PACKAGES=1 -DEIDOLON_PKG_OBJECTS=1 -DEIDOLON_PKG_CODECS=1 -DEIDOLON_PKG_RECODE=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_RT_DEMAND=1 -DEIDOLON_PKG_TEST=$(GUEST_PKG_TEST)))
.PHONY: guest-native-source guest-native-direct check-guest-native-source
guest-native-source: $(OUT)/guest-native-source/BOOTX64.EFI
guest-native-direct: $(OUT)/guest-native-direct/BOOTX64.EFI
check-guest-native-source: guest-native-source $(OUT)/guest-native-abi-demand/BOOTX64.EFI
	$(PYTHON) tools/check_guest_native_source.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_guest_native_abi.py --demand --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-native-console
check-guest-native-console: guest-native-source
	$(PYTHON) tools/check_guest_native_console.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# all, serial, ps2 or usb: which devices type the roguelike session.
ROGUELIKE_INPUT ?= all
.PHONY: check-guest-roguelike
check-guest-roguelike: guest-native-source
	$(PYTHON) tools/check_guest_roguelike.py --machine "$(MACHINE)" --build-dir "$(OUT)" --input "$(ROGUELIKE_INPUT)"

# M78: opt-in memory diagnostics; the ordinary source profile has no counters.
$(OUT)/guest/native-memory-blob.obj: guest/worker_blob.S $(OUT)/guest/native-memory.elf Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DGU_FLAT_FILE=\"$(OUT)/guest/native-memory.elf\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-native-memory,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h guest/object_codec.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h shell/eid_object.c shell/eid_object.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-memory-blob.obj $(OUT)/guest/object_codec_blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 -DEIDOLON_GUEST_NATIVE_PACKAGES=1 -DEIDOLON_PKG_OBJECTS=1 -DEIDOLON_PKG_CODECS=1 -DEIDOLON_PKG_RECODE=1 -DEIDOLON_PKG_TEST=$(GUEST_PKG_TEST)))
.PHONY: check-guest-native-memory
check-guest-native-memory: $(OUT)/guest-native-memory/BOOTX64.EFI $(OUT)/guest-native-source/BOOTX64.EFI
	$(PYTHON) tools/check_guest_native_memory.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M79: opt-in physical backing for the native source arenas.
$(OUT)/guest/native-demand-blob.obj: guest/worker_blob.S $(OUT)/guest/native-demand.elf Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DGU_FLAT_FILE=\"$(OUT)/guest/native-demand.elf\" -c "$<" -o "$@"
$(eval $(call build_efi,guest-native-demand,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h guest/backing_spans.c guest/backing_spans.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h guest/object_codec.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h shell/eid_object.c shell/eid_object.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-demand-blob.obj $(OUT)/guest/object_codec_blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 -DEIDOLON_GUEST_NATIVE_PACKAGES=1 -DEIDOLON_PKG_OBJECTS=1 -DEIDOLON_PKG_CODECS=1 -DEIDOLON_PKG_RECODE=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_RT_DEMAND=1 -DEIDOLON_PKG_TEST=$(GUEST_PKG_TEST)))
$(eval $(call build_efi,guest-native-demand-spread,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h guest/backing_spans.c guest/backing_spans.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h guest/object_codec.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h shell/eid_object.c shell/eid_object.h src/efs_service.c $(GUEST_HEADERS) $(OUT)/guest/luau-enter.obj $(OUT)/guest/native-demand-blob.obj $(OUT)/guest/object_codec_blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 -DEIDOLON_GUEST_NATIVE_PACKAGES=1 -DEIDOLON_PKG_OBJECTS=1 -DEIDOLON_PKG_CODECS=1 -DEIDOLON_PKG_RECODE=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_RT_DEMAND=1 -DEIDOLON_RT_SPREAD_TEST=1 -DEIDOLON_PKG_TEST=$(GUEST_PKG_TEST)))
.PHONY: check-guest-native-demand
check-guest-native-demand: $(OUT)/guest-native-demand/BOOTX64.EFI $(OUT)/guest-native-memory/BOOTX64.EFI
	$(PYTHON) tools/check_guest_native_demand.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_guest_native_source.py --demand --machine "$(MACHINE)" --build-dir "$(OUT)"

# M80: exercise one virtual arena across non-contiguous physical frames.
$(OUT)/host/check_backing_spans: guest/backing_spans.c guest/backing_spans.h tests/check_backing_spans.c src/handoff.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie tests/check_backing_spans.c guest/backing_spans.c -o "$@"
.PHONY: check-native-backing-spans
check-native-backing-spans: $(OUT)/host/check_backing_spans $(OUT)/guest-native-demand-spread/BOOTX64.EFI $(OUT)/guest-native-memory/BOOTX64.EFI
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_backing_spans
	$(PYTHON) tools/check_guest_native_demand.py --spread --machine "$(MACHINE)" --build-dir "$(OUT)"

# M58: run the same package suites against the native source guest.
.PHONY: check-guest-native-packages
check-guest-native-packages: guest-native-source $(OUT)/host/object-codec.so
	$(PYTHON) tools/check_guest_package_health.py --native --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--power-cut)
	$(PYTHON) tools/check_guest_package_modules.py --native --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_guest_package_deps.py --native --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_guest_package_objects.py --native --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--power-cut)
	$(PYTHON) tools/check_guest_package_codecs.py --native --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--timer-test)
	$(PYTHON) tools/check_guest_package_recode.py --native --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--power-cut)
	$(PYTHON) tools/check_guest_package_inspect.py --native --machine "$(MACHINE)" --build-dir "$(OUT)"

# Bounded, deterministic language conformance fuzzing against a host oracle.
$(OUT)/host/luau-compiler-oracle: tools/luau_compiler_oracle.cpp $(OUT)/host/compile-luau-fixture Makefile
	+$(MAKE) -C "$(M55_LUAU)" config=release build/release/libluauvm.a
	$(HOST_CXX) -std=c++17 -O2 -Wall -Wextra -Werror -I"$(M55_LUAU)/VM/include" -I"$(M55_LUAU)/Compiler/include" "$<" -o "$@" $(filter-out %libluaucommon.a,$(M55_HOST_LIBS)) "$(M55_LUAU)/build/release/libluauvm.a" "$(M55_LUAU)/build/release/libluaucommon.a"
.PHONY: check-native-compiler-fuzz
check-native-compiler-fuzz: guest-native-source $(OUT)/host/luau-compiler-oracle
	$(PYTHON) tools/check_native_compiler_fuzz.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(OUT)/host/check_native_luau_integer: tests/check_native_luau_integer.c guest/native_luau_integer.c Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -DEID_NATIVE_INTEGER_TEST tests/check_native_luau_integer.c guest/native_luau_integer.c -o "$@"
.PHONY: check-native-luau-integer
check-native-luau-integer: $(OUT)/host/check_native_luau_integer
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_native_luau_integer

# M59: include cold disk handoff and reuse completed package test stages.
.PHONY: check-native-package-gate
check-native-package-gate: guest-native-source guest-package-recode $(OUT)/host/object-codec.so
	$(PYTHON) tools/check_native_package_gate.py --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(filter 1,$(GUEST_PKG_TEST)),--fault-profile)

# M74 bounded resident frame-pool fixture, independent of normal broker images.
$(OUT)/guest/frame_blob.obj: guest/frame_blob.S Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-unknown-windows-msvc -Wall -Werror -c "$<" -o "$@"
$(eval $(call build_efi,guest-frame-pool,0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/broker.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h guest/backing_spans.c guest/backing_spans.h guest/frame_fixture.c $(GUEST_HEADERS) $(OUT)/guest/guest_enter.obj $(OUT)/guest/frame_blob.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_BROKER=1 -DEIDOLON_FRAME_FIXTURE=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_FRAME_SPREAD_TEST=1))
.PHONY: check-guest-frame-pool
check-guest-frame-pool: $(OUT)/guest-frame-pool/BOOTX64.EFI
	$(PYTHON) tools/check_guest_frame_pool.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(OUT)/host/check_frame_pool: tests/check_frame_pool.c guest/frame_pool.c guest/frame_pool.h guest/byte_ops.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie tests/check_frame_pool.c guest/frame_pool.c -o "$@"
$(OUT)/host/check_frame_pool_model $(OUT)/host/check_frame_pool_model_large: tests/check_frame_pool_model.c guest/frame_pool.c guest/frame_pool.h guest/byte_ops.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie $(if $(filter %_large,$@),-DN=9000) tests/check_frame_pool_model.c guest/frame_pool.c -o "$@"
.PHONY: check-frame-pool-host
check-frame-pool-host: $(OUT)/host/check_frame_pool $(OUT)/host/check_frame_pool_model $(OUT)/host/check_frame_pool_model_large
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_frame_pool
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_frame_pool_model 200000 1
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_frame_pool_model 200000 2
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_frame_pool_model_large 300000 3

# M84: validate a trusted release archive, never the working tree's objects.
RELEASE_SCOPE ?= full
RELEASE_JOBS ?= 4
.PHONY: check-release check-release-gate-host
check-release-gate-host:
	$(PYTHON) tests/check_release_gate.py
check-release:
	@test -n "$(RELEASE_ZIP)" -a -n "$(RELEASE_REPORT)" || { echo "Set RELEASE_ZIP and RELEASE_REPORT" >&2; exit 2; }
	$(PYTHON) tools/release_gate.py --archive "$(RELEASE_ZIP)" --report "$(RELEASE_REPORT)" --scope "$(RELEASE_SCOPE)" --jobs "$(RELEASE_JOBS)" --machine "$(MACHINE)"

.PHONY: check-release-ring3 check-release-package-parity check-release-native-repro
check-release-ring3:
	+$(MAKE) OUT="$(OUT)/compat-probe" LUAU_DIR="$(LUAU_DIR)" GUEST_RT_PROBE=1 GUEST_RT_DEBUG=1 check-guest-ring3
check-release-package-parity: guest-native-source guest-package-recode
	$(PYTHON) tools/check_guest_package_modules.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_guest_package_reads.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_guest_package_handoff.py --machine "$(MACHINE)" --build-dir "$(OUT)"
check-release-native-repro: guest-native-source
	+$(MAKE) OUT="$(OUT)/native-repeat" guest-native-source
	cmp "$(OUT)/guest/native-source.elf" "$(OUT)/native-repeat/guest/native-source.elf"
	cmp "$(OUT)/guest-native-source/BOOTX64.EFI" "$(OUT)/native-repeat/guest-native-source/BOOTX64.EFI"
	$(PYTHON) tools/check_native_cxx_link_map.py "$(OUT)/guest/native-source.map" "$(OUT)/native-repeat/guest/native-source.map"
	@echo "Native same-host independent output trees: ELF and EFI byte-identical PASS"

# M97: exercise real compiler invocations under different host defaults.
.PHONY: check-release-native-host-defaults
check-release-native-host-defaults: guest-native-source
	mkdir -p "$(OUT)/forced-defaults/bin"
	printf '%s\n' '#!/bin/sh' 'exec c++ -D_FORTIFY_SOURCE=3 -fstack-protector-strong "$$@"' > "$(OUT)/forced-defaults/bin/forced-c++"
	printf '%s\n' '#!/bin/sh' 'exec cc -D_FORTIFY_SOURCE=3 -fstack-protector-strong "$$@"' > "$(OUT)/forced-defaults/bin/forced-cc"
	chmod +x "$(OUT)/forced-defaults/bin/forced-c++" "$(OUT)/forced-defaults/bin/forced-cc"
	+$(MAKE) OUT="$(OUT)/forced-defaults" HOST_CXX="$(abspath $(OUT)/forced-defaults/bin/forced-c++)" HOST_CC="$(abspath $(OUT)/forced-defaults/bin/forced-cc)" guest-native-source
	cmp "$(OUT)/guest/native-source.elf" "$(OUT)/forced-defaults/guest/native-source.elf"
	cmp "$(OUT)/guest-native-source/BOOTX64.EFI" "$(OUT)/forced-defaults/guest-native-source/BOOTX64.EFI"
	@echo "Native host-defaults: forced glibc fortify and stack protector leave ELF and EFI byte-identical PASS"

# M90: an opt-in native Luau client of the restartable file broker.
$(OUT)/guest/native-broker-blobs.obj: guest/broker_blobs.S $(foreach i,1 2 3,$(OUT)/guest/broker-$(i).bin) Makefile
	$(CLANG) --target=x86_64-unknown-windows-msvc -DB_FIRST=\"$(OUT)/guest/broker-1.bin\" -DB_NEXT=\"$(OUT)/guest/broker-2.bin\" -DB_BAD=\"$(OUT)/guest/broker-3.bin\" -c "$<" -o "$@"
define build_native_broker
$(call build_efi,$(1),0,1,$(filter-out src/efs_fixture.c,$(FS_SOURCES)) $(TIME_SOURCES) guest/guest_kernel.c guest/runtime.c guest/runtime.h guest/backing_spans.c guest/backing_spans.h guest/frame_pool.c guest/frame_pool.h guest/frame_seed.c guest/frame_seed.h guest/object_codec.h shell/eid_dispatch.c shell/eid_package.c shell/eid_package.h shell/eid_package_limits.h shell/eid_object.c shell/eid_object.h src/efs_service.c $(GUEST_HEADERS) $(if $(findstring -DEIDOLON_AP_EXEC=1,$(3)),$(OUT)/ap-exec/luau-enter.obj,$(OUT)/guest/luau-enter.obj) $(OUT)/guest/native-source-blob.obj $(OUT)/guest/object_codec_blob.obj guest/broker.c guest/broker.h guest/broker_files.c guest/broker_files.h $(4) $(OUT)/guest/native-broker-blobs.obj,-DEIDOLON_NATIVE_FS=1 -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_GUEST_NATIVE=1 -DEIDOLON_GUEST_NATIVE_PACKAGES=1 -DEIDOLON_PKG_OBJECTS=1 -DEIDOLON_PKG_CODECS=1 -DEIDOLON_PKG_RECODE=1 -DEIDOLON_FRAME_SEED=1 -DEIDOLON_NVME_FRAME_LEASES=1 -DEIDOLON_RT_DEMAND=1 -DEIDOLON_PKG_TEST=$(if $(5),$(5),0) -DEIDOLON_NATIVE_BROKER=1 -DEIDOLON_BROKER_FILES=1 -DEIDOLON_BROKER_MULTI=1 -DEIDOLON_BROKER_CLIENT_LEASES=1 -DEIDOLON_BROKER_SERVICE_ONLY=1 -DEIDOLON_NATIVE_BROKER_TEST=$(2) $(3))
endef
$(eval $(call build_native_broker,guest-native-journal,0))
$(eval $(call build_native_broker,guest-native-journal-test,1))
$(eval $(call build_native_broker,guest-native-journal-fence,0,-DEIDOLON_BROKER_FLUSH_FIXTURE=2))
.PHONY: guest-native-journal check-guest-native-journal
guest-native-journal: $(OUT)/guest-native-journal/BOOTX64.EFI
check-guest-native-journal: guest-native-journal $(OUT)/guest-native-journal-test/BOOTX64.EFI $(OUT)/guest-native-journal-fence/BOOTX64.EFI
	$(PYTHON) tools/check_guest_native_journal.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M91: ordinary staged filesystem protocol on the restartable broker.
# M94: brokered storage is the default native source image, with direct
# storage available only through its explicit fallback target.
$(eval $(call build_native_broker,guest-native-source,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1,guest/native_fs_receipt.c guest/native_fs_receipt.h,$(GUEST_PKG_TEST)))
# Keep M91's named comparison image using exactly the same build recipe.
$(eval $(call build_native_broker,guest-native-broker-fs,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1,guest/native_fs_receipt.c guest/native_fs_receipt.h,$(GUEST_PKG_TEST)))
$(eval $(call build_native_broker,guest-native-broker-fs-test,1,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1,guest/native_fs_receipt.c guest/native_fs_receipt.h))
$(eval $(call build_native_broker,guest-native-broker-fs-fence,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_BROKER_FLUSH_FIXTURE=2,guest/native_fs_receipt.c guest/native_fs_receipt.h))
.PHONY: guest-native-broker-fs check-guest-native-broker-fs
guest-native-broker-fs: $(OUT)/guest-native-broker-fs/BOOTX64.EFI
check-guest-native-broker-fs: guest-native-broker-fs $(OUT)/guest-native-broker-fs-test/BOOTX64.EFI $(OUT)/guest-native-broker-fs-fence/BOOTX64.EFI
	$(PYTHON) tools/check_guest_native_broker_fs.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-file-capabilities
check-guest-file-capabilities: guest-native-source $(OUT)/guest-native-broker-fs-test/BOOTX64.EFI
	$(PYTHON) tools/check_guest_file_capabilities.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-directory-drafts
check-guest-directory-drafts: guest-native-source $(OUT)/guest-native-broker-fs-test/BOOTX64.EFI
	$(PYTHON) tools/check_guest_directory_drafts.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-working-copies
check-guest-working-copies: guest-native-source $(OUT)/guest-native-broker-fs-test/BOOTX64.EFI $(OUT)/guest/native-user.elf
	$(PYTHON) tools/check_guest_working_copies.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-working-copy-checkpoints
check-guest-working-copy-checkpoints: guest-native-source $(OUT)/guest-native-broker-fs-test/BOOTX64.EFI
	$(PYTHON) tools/check_guest_working_copy_checkpoints.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# M98: kernel clocks, entropy and random-ID volumes inside Eidolon.
$(OUT)/host/check_entropy: tests/check_entropy.c src/entropy.c src/entropy.h src/trial_hash.c src/hash.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_entropy.c src/entropy.c src/trial_hash.c -o "$@"
$(OUT)/host/check_clock: tests/check_clock.c src/clock.c src/clock.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_clock.c src/clock.c -o "$@"
# F3: lifecycle vocabulary conformance over EidolonFS, the service and receipts.
$(OUT)/host/check_lifecycle: tests/check_lifecycle.c src/lifecycle.h src/efs.c src/efs.h src/efs_service.c src/efs_service.h src/efs_service_internal.h src/trial_hash.c src/hash.h guest/native_fs_receipt.c guest/native_fs_receipt.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_lifecycle.c src/efs.c src/efs_service.c src/trial_hash.c guest/native_fs_receipt.c -o "$@"
# Wave 1: log ring and persistence, console terminal model, keyboard decoding.
$(OUT)/host/check_log: tests/check_log.c src/log.c src/log.h src/clock.c src/clock.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -DEIDOLON_CLOCK_HOST=1 -Isrc tests/check_log.c src/log.c src/clock.c -o "$@"
$(OUT)/host/check_fb_console: tests/check_fb_console.c src/fb_console.c src/fb_console.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_fb_console.c src/fb_console.c -o "$@"
$(OUT)/host/check_settings: tests/check_settings.c src/settings.c src/settings.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_settings.c src/settings.c -o "$@"
$(OUT)/host/check_crash_policy: tests/check_crash_policy.c src/crash_policy.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_crash_policy.c -o "$@"
$(OUT)/host/check_hpet: tests/check_hpet.c src/hpet.c src/hpet.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_hpet.c src/hpet.c -o "$@"
$(OUT)/host/check_ioapic: tests/check_ioapic.c src/ioapic.c src/ioapic.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_ioapic.c src/ioapic.c -o "$@"
$(OUT)/host/check_keyboard: tests/check_keyboard.c src/keyboard.c src/keyboard.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/check_keyboard.c src/keyboard.c -o "$@"
.PHONY: check-native-time-host check-guest-native-time
check-native-time-host: $(OUT)/host/check_entropy $(OUT)/host/check_clock $(OUT)/host/check_lifecycle $(OUT)/host/check_log $(OUT)/host/check_fb_console $(OUT)/host/check_keyboard $(OUT)/host/check_ioapic $(OUT)/host/check_settings $(OUT)/host/check_crash_policy $(OUT)/host/check_hpet $(OUT)/host/check_probe
	$(OUT)/host/check_entropy
	$(OUT)/host/check_clock
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_lifecycle
	$(OUT)/host/check_log
	$(OUT)/host/check_fb_console
	$(OUT)/host/check_keyboard
	$(OUT)/host/check_ioapic
	$(OUT)/host/check_settings
	$(OUT)/host/check_crash_policy
	$(OUT)/host/check_hpet
	$(OUT)/host/check_probe
check-guest-native-time: guest-native-source check-native-time-host
	$(PYTHON) tools/check_guest_native_time.py --machine "$(MACHINE)" --build-dir "$(OUT)"
.PHONY: check-guest-local-console
check-guest-local-console: guest-native-source
	$(PYTHON) tools/check_guest_local_console.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-usb-keyboard
check-guest-usb-keyboard: guest-native-source $(OUT)/host/check_usb_boot_keys
	ASAN_OPTIONS=detect_leaks=0 $(OUT)/host/check_usb_boot_keys
	$(PYTHON) tools/check_guest_usb_keyboard.py --machine "$(MACHINE)" --build-dir "$(OUT)"
$(OUT)/host/check_usb_boot_keys: tests/check_usb_boot_keys.c src/usb_boot_keys.c src/usb_boot_keys.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -Isrc tests/check_usb_boot_keys.c src/usb_boot_keys.c -o "$@"

.PHONY: check-guest-native-write-protection
check-guest-native-write-protection: guest-native-source
	$(PYTHON) tools/check_guest_native_write_protection.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-native-broker-parity
check-guest-native-broker-parity: guest-native-broker-fs $(OUT)/host/object-codec.so
	$(PYTHON) tools/check_guest_native_source.py --broker-fs --machine "$(MACHINE)" --build-dir "$(OUT)"
	@set -e; for suite in health modules deps objects codecs recode inspect; do \
		echo "Brokered native package $$suite"; \
		$(PYTHON) "tools/check_guest_package_$$suite.py" --broker-fs --machine "$(MACHINE)" --build-dir "$(OUT)"; \
	done

.PHONY: check-guest-native-promotion
check-guest-native-promotion: guest-native-source guest-native-direct guest-native-broker-fs
	cmp "$(OUT)/guest-native-source/BOOTX64.EFI" "$(OUT)/guest-native-broker-fs/BOOTX64.EFI"
	$(PYTHON) tools/check_guest_native_promotion.py --machine "$(MACHINE)" --build-dir "$(OUT)"

# Isolated AP bring-up image. Application processors return one computed
# result and park; none may access the worker, allocator or filesystems.
$(OUT)/ap-probe/ap_trampoline.obj: src/ap_trampoline.S Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-unknown-windows-msvc -c $< -o $@
$(eval $(call build_efi,ap-probe,0,0,src/clock.c src/clock.h src/probe_acpi.c src/probe_acpi.h src/ap_probe.c src/ap_probe.h $(OUT)/ap-probe/ap_trampoline.obj,-DEIDOLON_AP_PROBE=1))
$(OUT)/ap-exec/luau-enter.obj: guest/guest_enter.S Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-unknown-windows-msvc -DEIDOLON_GUEST_LUAU=1 -DEIDOLON_AP_EXEC=1 -c $< -o $@
$(OUT)/ap-exec/ap_trampoline.obj: src/ap_trampoline.S Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-unknown-windows-msvc -DEIDOLON_AP_EXEC=1 -c $< -o $@
$(eval $(call build_native_broker,guest-native-smp-probe,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_AP_PROBE=1 -DEIDOLON_AP_EXEC=1,guest/native_fs_receipt.c guest/native_fs_receipt.h src/ap_probe.c src/ap_probe.h src/core_pool.c src/core_pool.h $(OUT)/ap-exec/ap_trampoline.obj))
# Workbench (docs/workbench.md U1): the SMP broker kernel, the eid Luau REPL
# and jobs, plus the build handoff (lub1 in Eidolon, keep, put).
$(eval $(call build_native_broker,guest-workbench,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_AP_PROBE=1 -DEIDOLON_AP_EXEC=1 -DEIDOLON_BUILD_HANDOFF=1,guest/build_handoff.h guest/build_handoff.inc guest/native_fs_receipt.c guest/native_fs_receipt.h src/ap_probe.c src/ap_probe.h src/core_pool.c src/core_pool.h $(OUT)/ap-exec/ap_trampoline.obj))
$(eval $(call build_native_broker,guest-model-resident,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_AP_PROBE=1 -DEIDOLON_AP_EXEC=1 -DEIDOLON_MODEL_LINK=1 -DEIDOLON_CONVERSATION=1 -DEIDOLON_HOST_TOOLS=1 -DEIDOLON_RESTORE_POINTS=1,guest/tool_link.inc guest/conversation.inc guest/conversation.h guest/model_link.inc guest/model_link.h guest/model_wire.h guest/native_fs_receipt.c guest/native_fs_receipt.h src/ap_probe.c src/ap_probe.h src/core_pool.c src/core_pool.h $(OUT)/ap-exec/ap_trampoline.obj))
# Replay R4.3: the SMP probe kernel with cpuid left to the debug registers
# even where it can fault, to compare the two ways on one machine.
$(eval $(call build_native_broker,guest-native-smp-guard,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_AP_PROBE=1 -DEIDOLON_AP_EXEC=1 -DEIDOLON_CPUID_TRAP_GUARD=1,guest/native_fs_receipt.c guest/native_fs_receipt.h src/ap_probe.c src/ap_probe.h src/core_pool.c src/core_pool.h $(OUT)/ap-exec/ap_trampoline.obj))
# Replay R4.4 fault injection (tests only): a stepped page's revoke is lost
# once per launch, so the sealed check's invalidation and reseal run.
$(eval $(call build_native_broker,guest-native-smp-inject,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_AP_PROBE=1 -DEIDOLON_AP_EXEC=1 -DEIDOLON_STEP_INJECT_UNSEALED=1,guest/native_fs_receipt.c guest/native_fs_receipt.h src/ap_probe.c src/ap_probe.h src/core_pool.c src/core_pool.h $(OUT)/ap-exec/ap_trampoline.obj))
# Diagnostics (tools/kvm_diagnose.py): the default kernel without the boot probes.
$(eval $(call build_native_broker,guest-native-smp-noprobe,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_AP_PROBE=1 -DEIDOLON_AP_EXEC=1 -DEIDOLON_NO_BOOT_PROBES=1,guest/native_fs_receipt.c guest/native_fs_receipt.h src/ap_probe.c src/ap_probe.h src/core_pool.c src/core_pool.h $(OUT)/ap-exec/ap_trampoline.obj))
# Replay R0's invariant checker: the SMP probe kernel, checking every call.
$(eval $(call build_native_broker,guest-native-replay-check,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_AP_PROBE=1 -DEIDOLON_AP_EXEC=1 -DEIDOLON_REPLAY_CHECK=1,guest/kernel_replay_check.inc guest/native_fs_receipt.c guest/native_fs_receipt.h src/ap_probe.c src/ap_probe.h src/core_pool.c src/core_pool.h $(OUT)/ap-exec/ap_trampoline.obj))
$(eval $(call build_native_broker,guest-native-smp-stall,0,-DEIDOLON_NATIVE_BROKER_FS=1 -DEIDOLON_LAUNCH=1 -DEIDOLON_AP_PROBE=1 -DEIDOLON_AP_EXEC=1 -DEIDOLON_AP_EXEC_TEST=1,guest/native_fs_receipt.c guest/native_fs_receipt.h src/ap_probe.c src/ap_probe.h src/core_pool.c src/core_pool.h $(OUT)/ap-exec/ap_trampoline.obj))
.PHONY: check-native-smp-bringup
check-native-smp-bringup: $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest-native-smp-stall/BOOTX64.EFI $(OUT)/guest/launch-user.elf $(OUT)/guest/launch-statics.elf
	@set -e; for n in 1 2 4; do \
	  $(PYTHON) tools/check_guest_launch.py --machine "$(MACHINE)" --build-dir "$(OUT)" --image guest-native-smp-probe --smp $$n; \
	done
	$(PYTHON) tools/check_ap_stall.py --machine "$(MACHINE)" --build-dir "$(OUT)"
	$(PYTHON) tools/check_guest_working_copies.py --smp-only --machine "$(MACHINE)" --build-dir "$(OUT)"
.PHONY: check-native-smt
check-native-smt: $(OUT)/guest-native-smp-probe/BOOTX64.EFI
	$(PYTHON) tools/check_ap_probe.py --machine "$(MACHINE)" --build-dir "$(OUT)" --smt
.PHONY: check-ap-probe
check-ap-probe: $(OUT)/ap-probe/BOOTX64.EFI
	$(PYTHON) tools/check_ap_probe.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(OUT)/host/check_core_pool: tests/check_core_pool.c src/core_pool.c src/core_pool.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -pedantic -Isrc tests/check_core_pool.c src/core_pool.c -o "$@"
.PHONY: check-core-pools
check-core-pools: $(OUT)/host/check_core_pool
	$(OUT)/host/check_core_pool

# Machines from 256 MiB to 6 GiB: the seed moves the kernel image below the
# program range and the pool takes every eligible frame.
check-guest-machine-sizes: $(OUT)/guest-native-launch/BOOTX64.EFI $(OUT)/guest/launch-user.elf $(OUT)/guest/launch-statics.elf
	$(PYTHON) tools/check_guest_machine_sizes.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-kernel-parts
check-guest-kernel-parts: $(OUT)/boot/BOOTX64.EFI $(OUT)/guest-worker/BOOTX64.EFI $(OUT)/guest-model-link/BOOTX64.EFI
	+$(PYTHON) tools/check_guest_kernel_parts.py --make "$(MAKE)" --build-dir "$(OUT)"

.PHONY: check-guest-resident-launch
check-guest-resident-launch: $(OUT)/guest-native-smp-probe/BOOTX64.EFI $(OUT)/guest/launch-user.elf
	$(PYTHON) tools/check_guest_resident_launch.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-guest-colleague
check-guest-colleague: $(OUT)/guest-model-resident/BOOTX64.EFI $(OUT)/guest/native-script.elf
	$(PYTHON) tests/check_guest_colleague.py --machine "$(MACHINE)" --build-dir "$(OUT)"


.PHONY: check-guest-kept-jobs
check-guest-kept-jobs: $(OUT)/guest-model-resident/BOOTX64.EFI $(OUT)/guest/launch-user.elf
	$(PYTHON) tools/check_guest_kept_jobs.py --machine "$(MACHINE)" --build-dir "$(OUT)"

.PHONY: check-inbox-host
check-inbox-host:
	$(PYTHON) tests/check_inbox_follow.py

.PHONY: check-guest-inbox
check-guest-inbox: $(OUT)/guest-model-resident/BOOTX64.EFI $(OUT)/guest/native-script.elf
	$(PYTHON) tests/check_guest_inbox.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(OUT)/guest/tool-probe.elf: tests/guest_tool_probe.c guest/native_user.c guest/native_user.h guest/native_user.ld $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c tests/guest_tool_probe.c -o $(@D)/tool-probe.o
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c guest/native_user.c -o $(@D)/tool-user.o
	$(GUEST_ELF_LINK) -T guest/native_user.ld --build-id=none --no-undefined -z max-page-size=4096 $(@D)/tool-probe.o $(@D)/tool-user.o -o "$@"

.PHONY: check-tool-host check-guest-host-tools check-guest-host-tool-wire
check-tool-host:
	PYTHONPATH=tools $(PYTHON) tests/check_tool_host.py

check-guest-host-tools: $(OUT)/guest-model-resident/BOOTX64.EFI $(OUT)/guest/tool-probe.elf
	PYTHONPATH=tools $(PYTHON) tests/check_guest_host_tools.py --machine "$(MACHINE)" --build-dir "$(OUT)" $(if $(strip $(LUB_TOOL_REPO)),--lub-repo "$(LUB_TOOL_REPO)") $(if $(strip $(EIDOLON_TOOL_PIN)),--eidolon-pin "$(EIDOLON_TOOL_PIN)")

check-guest-host-tool-wire: check-tool-host $(OUT)/guest-model-resident/BOOTX64.EFI $(OUT)/guest/tool-probe.elf
	PYTHONPATH=tools $(PYTHON) tests/check_guest_host_tools.py --fixture --machine "$(MACHINE)" --build-dir "$(OUT)"
	PYTHONPATH=tools $(PYTHON) tests/check_guest_tool_reboot.py --machine "$(MACHINE)" --build-dir "$(OUT)"

$(OUT)/guest/restore-probe.elf: tests/guest_restore_probe.c guest/native_user.c guest/native_user.h guest/native_user.ld guest/conversation.h $(GUEST_HEADERS) Makefile
	mkdir -p $(@D)
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c tests/guest_restore_probe.c -o $(@D)/restore-probe.o
	$(CLANG) --target=x86_64-none-elf -std=c11 -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -mno-red-zone -Wall -Wextra -Werror -c guest/native_user.c -o $(@D)/restore-user.o
	$(GUEST_ELF_LINK) -T guest/native_user.ld --build-id=none --no-undefined -z max-page-size=4096 $(@D)/restore-probe.o $(@D)/restore-user.o -o "$@"

.PHONY: check-guest-restore
check-guest-restore: $(OUT)/guest-model-resident/BOOTX64.EFI $(OUT)/guest/restore-probe.elf
	PYTHONPATH=tools $(PYTHON) tests/check_guest_restore.py --machine "$(MACHINE)" --build-dir "$(OUT)"
