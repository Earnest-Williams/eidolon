VAX780_DIR = $(OUT)/vax780
VAX_AS ?= vax-netbsdelf-as
SIMH_VAX780 ?= vax780

.PHONY: vax780 check-vax780
vax780: $(VAX780_DIR)/eidolon-rp06.dsk

$(VAX780_DIR)/seed.o: ports/vax780/seed.S ports/vax780/target.mk
	mkdir -p "$(@D)"
	$(VAX_AS) -o "$@" "$<"

$(VAX780_DIR)/eidolon-rp06.dsk: $(VAX780_DIR)/seed.o ports/vax780/disk.py ports/vax780/boot.ini
	$(PYTHON) ports/vax780/disk.py "$<" "$@"
	cp ports/vax780/boot.ini "$(@D)/boot.ini"

check-vax780: $(VAX780_DIR)/eidolon-rp06.dsk
	$(PYTHON) ports/vax780/check.py "$(SIMH_VAX780)" "$<"
