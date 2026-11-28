B5500_DIR = $(OUT)/b5500
RETRO_B5500 ?= $(OUT)/deps/retro-b5500
NODE ?= node

.PHONY: b5500 check-b5500
b5500: $(B5500_DIR)/eidolon-b5500.card

$(B5500_DIR)/eidolon-b5500.card: ports/b5500/deck.py ports/b5500/seed.b55
	mkdir -p "$(@D)"
	$(PYTHON) ports/b5500/deck.py ports/b5500/seed.b55 "$@"

check-b5500: $(B5500_DIR)/eidolon-b5500.card
	$(NODE) ports/b5500/check.cjs "$(RETRO_B5500)" "$<"
