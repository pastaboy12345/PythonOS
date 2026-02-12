# PythonOS (Minimal x86_64 kernel + MicroPython REPL + rootfs)

This is a minimal freestanding kernel that boots with GRUB on x86_64,
uses framebuffer/VGA output, starts a MicroPython REPL, and mounts a
persistent disk-backed root filesystem.

## Requirements

- `x86_64-elf-gcc`
- `x86_64-elf-ld`
- `nasm`
- `grub-mkrescue`
- `qemu-system-x86_64`
- OVMF firmware files for UEFI testing (`OVMF_CODE.fd`, `OVMF_VARS.fd`)
- MicroPython source tree at `/home/william/micropython`

## Build

```sh
make
make iso
```

## Run

```sh
make run
```

This creates/uses `build/rootfs.img` as the writable rootfs disk.
Delete that file to reset the filesystem from scratch.
The ISO also embeds a snapshot of `build/rootfs.img` as `/boot/rootfs.img`.

Headless serial mode:

```sh
make run-headless
```

UEFI mode (OVMF):

```sh
make run-uefi
```

UEFI headless mode:

```sh
make run-uefi-headless
```

If auto-detection does not find your OVMF firmware, pass paths explicitly:

```sh
make run-uefi \
  OVMF_CODE=/path/to/OVMF_CODE.fd \
  OVMF_VARS_TEMPLATE=/path/to/OVMF_VARS.fd
```

Notes:

- The existing GRUB multiboot2 kernel path is reused for BIOS and UEFI.
- `iso`/`iso-uefi` both build the same ISO output (`build/pythonos.iso`).
- If ATA disk access is unavailable at boot (common on some UEFI setups), the kernel
  uses the embedded ISO rootfs snapshot in read-only mode so wallpapers/themes still load.
- After changing `build/rootfs.img` via `rootfs-put`/`rootfs-rm`, rebuild ISO (`make iso`)
  before booting if you want those changes reflected in the embedded fallback.

## Host Rootfs Tool

You can copy images (or any files) directly into `build/rootfs.img` from host:

```sh
make rootfs-put SRC=path/to/wallpaper.png
make rootfs-put SRC=path/to/cursor.bmp DEST=cursor.bmp
make rootfs-ls
make rootfs-rm NAME=old.png
```

Direct tool usage:

```sh
python3 tools/rootfs_tool.py put build/rootfs.img path/to/file.png
python3 tools/rootfs_tool.py ls build/rootfs.img
python3 tools/rootfs_tool.py rm build/rootfs.img file.png
```

## Notes

- Rootfs is a simple persistent on-disk filesystem (flat files).
- Rootfs limits: up to `8` files, each up to `5 MiB`.
- Built-in image assets are written to rootfs if missing:
  - `bootlogo.pim` (boot splash logo)
  - `wallpaper.pim` (desktop tiled background)
  - `cursor.pim` (desktop cursor RGBA image)
- `graphics.draw_image(...)` and `graphics.image_info(...)` support:
  - `.pim` (`"PIM1"` + `<u16 width><u16 height><u8 channels>` + 3 reserved bytes + RGB/RGBA pixels)
  - `.bmp` (24/32-bit BI_RGB)
  - `.png` (non-interlaced 8-bit grayscale/RGB/RGBA)
- Shell command `viewer [file]` launches the image viewer app.
- MicroPython is integrated as a minimal kernel port in `mpport/`.
- GC is currently disabled and a simple bump allocator is used.
