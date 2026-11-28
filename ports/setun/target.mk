SETUN_DIR = $(OUT)/setun
SETUN_C_REPO ?= $(OUT)/deps/Emulator-Setun-1958
SETUN_PY_REPO ?= $(OUT)/deps/setun

.PHONY: setun check-setun
setun: $(SETUN_DIR)/ptr1/paper.txt

$(SETUN_DIR)/ptr1/paper.txt: ports/setun/seed.setun ports/setun/pack.py
	$(PYTHON) ports/setun/pack.py "$<" "$(SETUN_DIR)"

check-setun: $(SETUN_DIR)/ptr1/paper.txt
	$(PYTHON) ports/setun/check.py ports/setun/seed.setun "$<" "$(SETUN_C_REPO)" "$(SETUN_PY_REPO)"
