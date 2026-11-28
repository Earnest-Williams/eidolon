ARMVIRT_DIR = $(OUT)/armvirt
ARMVIRT_FLAGS = --target=aarch64-none-elf -ffreestanding -fno-stack-protector -mgeneral-regs-only -mstrict-align -Wall -Wextra -Werror -O2
.PHONY: armvirt check-armvirt
armvirt: $(ARMVIRT_DIR)/eidolon.img

$(ARMVIRT_DIR)/eidolon.img: ports/armvirt/start.S ports/armvirt/survey.c ports/armvirt/fdt.c ports/armvirt/fdt.h ports/armvirt/peripheral.h ports/armvirt/board_pci.h ports/armvirt/board_pci.c ports/armvirt/xhci.c ports/armvirt/usb_class.h ports/armvirt/usb_class.c ports/armvirt/usbdesc.c ports/armvirt/usbdesc.h ports/armvirt/virtpci_wire.h ports/armvirt/virtpci_wire.c ports/armvirt/peripheral.c ports/armvirt/peripheral_plan.c ports/armvirt/image.ld ports/armvirt/target.mk Makefile
	mkdir -p "$(@D)"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/start.S -o "$(@D)/start.o"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/survey.c -o "$(@D)/survey.o"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/fdt.c -o "$(@D)/fdt.o"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/peripheral.c -o "$(@D)/peripheral.o"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/peripheral_plan.c -o "$(@D)/peripheral_plan.o"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/board_pci.c -o "$(@D)/board_pci.o"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/xhci.c -o "$(@D)/xhci.o"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/usbdesc.c -o "$(@D)/usbdesc.o"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/virtpci_wire.c -o "$(@D)/virtpci_wire.o"
	$(CLANG) $(ARMVIRT_FLAGS) -c ports/armvirt/usb_class.c -o "$(@D)/usb_class.o"
	$(ARM_LD) --build-id=none -T ports/armvirt/image.ld --oformat=binary -o "$@" "$(@D)/start.o" "$(@D)/survey.o" "$(@D)/fdt.o" "$(@D)/peripheral.o" "$(@D)/peripheral_plan.o" "$(@D)/board_pci.o" "$(@D)/xhci.o" "$(@D)/usbdesc.o" "$(@D)/virtpci_wire.o" "$(@D)/usb_class.o"

check-armvirt: armvirt
	$(PYTHON) ports/armvirt/check.py --image "$(ARMVIRT_DIR)/eidolon.img" --out "$(ARMVIRT_DIR)/evidence"

.PHONY: fuzz-armvirt
fuzz-armvirt: check-armvirt $(ARMVIRT_DIR)/fuzz
	ASAN_OPTIONS=detect_leaks=0 $(ARMVIRT_DIR)/fuzz $(ARMVIRT_DIR)/evidence/rich/board.dtb $(ARMVIRT_DIR)/evidence/sparse/board.dtb $(ARMVIRT_DIR)/evidence/sve-off/board.dtb

$(ARMVIRT_DIR)/fuzz: ports/armvirt/fuzz.c ports/armvirt/fdt.c ports/armvirt/fdt.h
	mkdir -p "$(@D)"
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all ports/armvirt/fdt.c ports/armvirt/fuzz.c -o "$@"

.PHONY: check-armvirt-drivers
check-armvirt-drivers: armvirt $(ARMVIRT_DIR)/check_plan
	ASAN_OPTIONS=detect_leaks=0 $(ARMVIRT_DIR)/check_plan
	$(PYTHON) ports/armvirt/check_drivers.py --image "$(ARMVIRT_DIR)/eidolon.img" --out "$(ARMVIRT_DIR)/driver-evidence"

$(ARMVIRT_DIR)/check_plan: ports/armvirt/check_plan.c ports/armvirt/peripheral_plan.c ports/armvirt/peripheral.h
	mkdir -p "$(@D)"
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie ports/armvirt/peripheral_plan.c ports/armvirt/check_plan.c -o "$@"

.PHONY: check-armvirt-pci-usb
check-armvirt-pci-usb: armvirt $(ARMVIRT_DIR)/check_bus_wire
	ASAN_OPTIONS=detect_leaks=0 $(ARMVIRT_DIR)/check_bus_wire
	$(PYTHON) ports/armvirt/check_pci_usb.py --image "$(ARMVIRT_DIR)/eidolon.img" --out "$(ARMVIRT_DIR)/pci-usb-evidence"

$(ARMVIRT_DIR)/check_bus_wire: ports/armvirt/check_bus_wire.c ports/armvirt/usbdesc.c ports/armvirt/usbdesc.h ports/armvirt/virtpci_wire.c ports/armvirt/virtpci_wire.h ports/armvirt/board_pci.h ports/armvirt/peripheral.h
	mkdir -p "$(@D)"
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie ports/armvirt/usbdesc.c ports/armvirt/virtpci_wire.c ports/armvirt/check_bus_wire.c -o "$@"

.PHONY: check-armvirt-usb-class
check-armvirt-usb-class: armvirt $(ARMVIRT_DIR)/check_usb_recipe
	ASAN_OPTIONS=detect_leaks=0 $(ARMVIRT_DIR)/check_usb_recipe
	$(PYTHON) ports/armvirt/check_usb_class.py --image "$(ARMVIRT_DIR)/eidolon.img" --out "$(ARMVIRT_DIR)/usb-class-evidence"

$(ARMVIRT_DIR)/check_usb_recipe: ports/armvirt/usb_class.c ports/armvirt/usb_class.h ports/armvirt/check_usb_recipe.c ports/armvirt/usbdesc.c ports/armvirt/usbdesc.h
	mkdir -p "$(@D)"
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie ports/armvirt/usbdesc.c ports/armvirt/usb_class.c ports/armvirt/check_usb_recipe.c -o "$@"
