# Intel 8008 / SIMH SCELBI-8B reset-loadable 8-bit seed.
I8008_DIR = $(OUT)/i8008
SIMH_SCELBI ?= scelbi

.PHONY: i8008 check-i8008
i8008: $(I8008_DIR)/eidolon-i8008.bin $(I8008_DIR)/eidolon-i8008.hex

$(I8008_DIR)/eidolon-i8008.bin $(I8008_DIR)/eidolon-i8008.hex &: ports/i8008/seed.asm ports/i8008/assemble.py ports/i8008/target.mk Makefile
	mkdir -p "$(@D)"
	$(PYTHON) ports/i8008/assemble.py ports/i8008/seed.asm "$(I8008_DIR)/eidolon-i8008.bin" "$(I8008_DIR)/eidolon-i8008.hex"

check-i8008: i8008
	$(PYTHON) ports/i8008/check.py "$(SIMH_SCELBI)" "$(I8008_DIR)"
