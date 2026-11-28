Z80_DIR = $(OUT)/z80
Z80_AS ?= z80asm
RC2014 ?= rc2014

.PHONY: z80 check-z80
z80: $(Z80_DIR)/eidolon-rc2014.rom

$(Z80_DIR)/eidolon-rc2014.rom: ports/z80/rc2014.asm ports/z80/target.mk
	mkdir -p "$(@D)"
	$(Z80_AS) -o "$@" "$<"

check-z80: z80
	$(PYTHON) ports/z80/check.py "$(RC2014)" "$(Z80_DIR)/eidolon-rc2014.rom"
