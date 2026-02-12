CC := x86_64-elf-gcc
LD := x86_64-elf-ld
AS := nasm
MAKE := make
GRUB_MKRESCUE := grub-mkrescue
QEMU := qemu-system-x86_64
SUDO ?= sudo

BUILD_DIR := build
ISO_ROOT := $(BUILD_DIR)/iso
KERNEL := $(BUILD_DIR)/kernel.elf
ISO := $(BUILD_DIR)/pythonos.iso
ROOTFS_IMG := $(BUILD_DIR)/rootfs.img
ROOTFS_SIZE_MB ?= 64
OVMF_CODE ?= $(firstword $(wildcard /usr/share/OVMF/OVMF_CODE.fd /usr/share/edk2-ovmf/x64/OVMF_CODE.fd /usr/share/edk2/x64/OVMF_CODE.fd /usr/share/OVMF/OVMF_CODE_4M.fd))
OVMF_VARS_TEMPLATE ?= $(firstword $(wildcard /usr/share/OVMF/OVMF_VARS.fd /usr/share/edk2-ovmf/x64/OVMF_VARS.fd /usr/share/edk2/x64/OVMF_VARS.fd /usr/share/OVMF/OVMF_VARS_4M.fd))
OVMF_VARS := $(BUILD_DIR)/OVMF_VARS.fd
MICROPY_PORT_DIR := mpport
MICROPY_LIB := $(MICROPY_PORT_DIR)/build/libmicropython.a

C_SOURCES := \
	src/kernel.c \
	src/console.c \
	src/serial.c \
	src/ata.c \
	src/keyboard.c \
	src/mouse.c \
	src/fs.c \
	src/libc.c

ASM_SOURCES := src/boot.asm

C_OBJECTS := $(C_SOURCES:src/%.c=$(BUILD_DIR)/%.o)
ASM_OBJECTS := $(ASM_SOURCES:src/%.asm=$(BUILD_DIR)/%.o)
OBJECTS := $(ASM_OBJECTS) $(C_OBJECTS)

CFLAGS := -std=gnu11 -O2 -ffreestanding -fno-stack-protector -fno-pic -m64 -mno-red-zone -Wall -Wextra
ASFLAGS := -f elf64
LDFLAGS := -T linker.ld -nostdlib -z max-page-size=0x1000

.PHONY: all iso iso-uefi run run-headless run-uefi run-uefi-headless clean micropython rootfs rootfs-ls rootfs-put rootfs-rm rootfs-theme-put rootfs-theme-rm rootfs-theme-unput usb-list flash-usb FORCE

all: $(KERNEL)

iso: $(ISO)

iso-uefi: $(ISO)

rootfs: $(ROOTFS_IMG)

rootfs-ls: $(ROOTFS_IMG)
	python3 tools/rootfs_tool.py ls $(ROOTFS_IMG)

# Usage:
#   make rootfs-put SRC=path/to/file.png
#   make rootfs-put SRC=path/to/file.png DEST=myimage.png
rootfs-put: $(ROOTFS_IMG)
	@if [ -z "$(SRC)" ]; then echo "usage: make rootfs-put SRC=path/to/file [DEST=name]"; exit 1; fi
	@python3 tools/rootfs_tool.py put $(ROOTFS_IMG) "$(SRC)" $(if $(DEST),--name "$(DEST)",)

# Usage:
#   make rootfs-rm NAME=file.png
rootfs-rm: $(ROOTFS_IMG)
	@if [ -z "$(NAME)" ]; then echo "usage: make rootfs-rm NAME=file"; exit 1; fi
	@python3 tools/rootfs_tool.py rm $(ROOTFS_IMG) "$(NAME)"

# Usage:
#   make rootfs-theme-put THEME_DIR=assets/theme
# Expects optional files in THEME_DIR:
#   theme_window_frame.pim theme_window_title.pim theme_window_body.pim
#   theme_taskbar.pim theme_startmenu.pim
rootfs-theme-put: $(ROOTFS_IMG)
	@if [ -z "$(THEME_DIR)" ]; then echo "usage: make rootfs-theme-put THEME_DIR=path/to/theme"; exit 1; fi
	@set -e; \
	for name in \
		theme_window_frame.pim \
		theme_window_title.pim \
		theme_window_body.pim \
		theme_taskbar.pim \
		theme_startmenu.pim; do \
		src="$(THEME_DIR)/$$name"; \
		if [ -f "$$src" ]; then \
			echo "put $$name"; \
			python3 tools/rootfs_tool.py put $(ROOTFS_IMG) "$$src" --name "$$name"; \
		else \
			echo "skip $$name (missing)"; \
		fi; \
	done

# Usage:
#   make rootfs-theme-rm
rootfs-theme-rm: $(ROOTFS_IMG)
	@python3 tools/rootfs_tool.py rm $(ROOTFS_IMG) \
		theme_window_frame.pim \
		theme_window_title.pim \
		theme_window_body.pim \
		theme_taskbar.pim \
		theme_startmenu.pim || true

# Usage:
#   make rootfs-theme-unput
rootfs-theme-unput: rootfs-theme-rm

# List removable/flash candidate disks.
usb-list:
	@lsblk -dpno NAME,SIZE,MODEL,TRAN,TYPE | awk '$$5=="disk" { print }'

# Usage:
#   make flash-usb USB=/dev/sdX CONFIRM=YES
#   make flash-usb USB=/dev/nvme0n1 CONFIRM=YES SUDO=
flash-usb: $(ISO)
	@if [ -z "$(USB)" ]; then \
		echo "usage: make flash-usb USB=/dev/sdX CONFIRM=YES [SUDO=sudo]"; \
		exit 1; \
	fi
	@if [ ! -b "$(USB)" ]; then \
		echo "error: $(USB) is not a block device"; \
		exit 1; \
	fi
	@if [ "$$(lsblk -dn -o TYPE "$(USB)" 2>/dev/null)" != "disk" ]; then \
		echo "error: $(USB) is not a whole-disk device (use /dev/sdX or /dev/nvme0n1)"; \
		exit 1; \
	fi
	@if [ "$(CONFIRM)" != "YES" ]; then \
		echo "refusing to flash without CONFIRM=YES"; \
		echo "this will overwrite ALL data on $(USB)"; \
		exit 1; \
	fi
	@echo "Unmounting mounted partitions on $(USB)..."
	@set -e; \
	for p in $$(lsblk -ln -o PATH "$(USB)" | tail -n +2); do \
		if grep -q "^$$p " /proc/mounts; then \
			$(SUDO) umount "$$p"; \
		fi; \
	done
	@echo "Flashing $(ISO) -> $(USB)"
	@$(SUDO) dd if="$(ISO)" of="$(USB)" bs=4M conv=fsync status=progress
	@$(SUDO) sync
	@echo "Flash complete."

micropython: $(MICROPY_LIB)

$(MICROPY_LIB): FORCE
	$(MAKE) -C $(MICROPY_PORT_DIR) BUILD=build lib

$(KERNEL): $(OBJECTS) $(MICROPY_LIB) linker.ld
	mkdir -p $(BUILD_DIR)
	$(LD) $(LDFLAGS) -o $@ $(OBJECTS) $(MICROPY_LIB)

$(ISO): $(KERNEL) $(ROOTFS_IMG) grub/grub.cfg
	mkdir -p $(ISO_ROOT)/boot/grub
	cp $(KERNEL) $(ISO_ROOT)/boot/kernel.elf
	cp $(ROOTFS_IMG) $(ISO_ROOT)/boot/rootfs.img
	cp grub/grub.cfg $(ISO_ROOT)/boot/grub/grub.cfg
	$(GRUB_MKRESCUE) -o $@ $(ISO_ROOT) >/dev/null 2>&1

$(ROOTFS_IMG):
	mkdir -p $(BUILD_DIR)
	truncate -s $(ROOTFS_SIZE_MB)M $@

$(BUILD_DIR)/%.o: src/%.c
	mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: src/%.asm
	mkdir -p $(BUILD_DIR)
	$(AS) $(ASFLAGS) $< -o $@

run: $(ISO) $(ROOTFS_IMG)
	$(QEMU) -cdrom $(ISO) -m 256M -serial stdio -drive file=$(ROOTFS_IMG),format=raw,if=ide,index=0,media=disk

run-headless: $(ISO) $(ROOTFS_IMG)
	$(QEMU) -cdrom $(ISO) -m 256M -display none -serial stdio -drive file=$(ROOTFS_IMG),format=raw,if=ide,index=0,media=disk

run-uefi: $(ISO) $(ROOTFS_IMG)
	@if [ -z "$(OVMF_CODE)" ] || [ ! -f "$(OVMF_CODE)" ]; then \
		echo "error: OVMF code firmware not found. Set OVMF_CODE=/path/to/OVMF_CODE.fd"; \
		exit 1; \
	fi
	@if [ -z "$(OVMF_VARS_TEMPLATE)" ] || [ ! -f "$(OVMF_VARS_TEMPLATE)" ]; then \
		echo "error: OVMF vars template not found. Set OVMF_VARS_TEMPLATE=/path/to/OVMF_VARS.fd"; \
		exit 1; \
	fi
	@cp "$(OVMF_VARS_TEMPLATE)" "$(OVMF_VARS)"
	$(QEMU) \
		-machine q35 \
		-m 256M \
		-vga std \
		-serial stdio \
		-drive if=pflash,format=raw,readonly=on,file="$(OVMF_CODE)" \
		-drive if=pflash,format=raw,file="$(OVMF_VARS)" \
		-cdrom $(ISO) \
		-drive file=$(ROOTFS_IMG),format=raw,if=ide,index=0,media=disk

run-uefi-headless: $(ISO) $(ROOTFS_IMG)
	@if [ -z "$(OVMF_CODE)" ] || [ ! -f "$(OVMF_CODE)" ]; then \
		echo "error: OVMF code firmware not found. Set OVMF_CODE=/path/to/OVMF_CODE.fd"; \
		exit 1; \
	fi
	@if [ -z "$(OVMF_VARS_TEMPLATE)" ] || [ ! -f "$(OVMF_VARS_TEMPLATE)" ]; then \
		echo "error: OVMF vars template not found. Set OVMF_VARS_TEMPLATE=/path/to/OVMF_VARS.fd"; \
		exit 1; \
	fi
	@cp "$(OVMF_VARS_TEMPLATE)" "$(OVMF_VARS)"
	$(QEMU) \
		-machine q35 \
		-m 256M \
		-vga std \
		-display none \
		-serial stdio \
		-drive if=pflash,format=raw,readonly=on,file="$(OVMF_CODE)" \
		-drive if=pflash,format=raw,file="$(OVMF_VARS)" \
		-cdrom $(ISO) \
		-drive file=$(ROOTFS_IMG),format=raw,if=ide,index=0,media=disk

clean:
	rm -rf $(BUILD_DIR)
	$(MAKE) -C $(MICROPY_PORT_DIR) BUILD=build clean

FORCE:
