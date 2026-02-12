# PythonOS Theme Tutorial (Host-Side)

This guide shows how to build and install desktop theme assets from your host machine.

## 1. What is currently skinnable

Current C window manager supports these image assets:

- `wallpaper.pim` (desktop background, tiled)
- `cursor.pim` (mouse cursor)
- `theme_window_frame.pim` (window outer border)
- `theme_window_title.pim` (window title bar)
- `theme_window_body.pim` (window body fill)
- `theme_taskbar.pim` (taskbar)
- `theme_startmenu.pim` (start menu panel)

Theme files are optional. If an asset is missing, PythonOS falls back to built-in colors.

## 2. Make source images

Use any image editor. Keep assets small for performance.

Recommended:

- Wallpaper: at or below your screen resolution
- Cursor: around `16x16` to `32x32`
- Theme tiles: small repeatable textures (for future use)

## 3. How to create the theme pictures

### Wallpaper (`wallpaper.pim`)

1. Create a canvas matching your VM display (for example `1024x768`).
2. Build a simple background:
- Base gradient
- 1-2 subtle noise/pattern layers
- Avoid very high-frequency detail (it costs decode + draw time)
3. Export as PNG (`wallpaper.png`).

Quick starter image from CLI:

```bash
magick -size 1024x768 gradient:'#0e1a2d-#243b5a' \
  -colorspace sRGB -define png:color-type=6 wallpaper.png
```

### Cursor (`cursor.pim`)

1. Create `24x24` RGBA canvas (transparent background).
2. Draw a high-contrast pointer (light fill + dark outline).
3. Keep opaque pixels minimal; alpha transparency is supported.
4. Export as PNG (`cursor.png`).

### Optional future theme tiles (`theme_*.pim`)

Even if not fully used yet, you can prepare assets now:

- `theme_window_frame.pim`: `16x16` or `32x32`
- `theme_window_title.pim`: `32x22` or `64x22`
- `theme_window_body.pim`: `16x16` or `32x32`
- `theme_taskbar.pim`: `64x34` or `128x34`
- `theme_startmenu.pim`: `64x64` or `128x128`

To make seamless tiles:

1. Use square power-of-two canvas (`16x16`, `32x32`, `64x64`).
2. Put major edges away from tile borders.
3. In your editor, apply offset preview (`+width/2`, `+height/2`) and fix seams.
4. Export each file as PNG.

## 4. Convert to `.pim`

Use your existing conversion flow (example with ImageMagick):

```bash
magick wallpaper.png PNG32:wallpaper_fixed.png
```

Then convert to your `.pim` format with your normal converter/tooling pipeline, producing:

- `wallpaper.pim`
- `cursor.pim`
- (optional) `theme_*.pim`

## 5. Put files into rootfs

Single file:

```bash
make rootfs-put SRC=wallpaper.pim DEST=wallpaper.pim
make rootfs-put SRC=cursor.pim DEST=cursor.pim
```

Bulk theme files from a directory:

```bash
make rootfs-theme-put THEME_DIR=assets/theme
```

This target tries to copy:

- `theme_window_frame.pim`
- `theme_window_title.pim`
- `theme_window_body.pim`
- `theme_taskbar.pim`
- `theme_startmenu.pim`

Remove all theme files:

```bash
make rootfs-theme-rm
```

Equivalent alias:

```bash
make rootfs-theme-unput
```

## 6. Verify files in rootfs

```bash
make rootfs-ls
```

## 7. Boot and test

```bash
make run
```

If desktop visuals do not change:

- Check exact destination names (`wallpaper.pim`, `cursor.pim`, etc.)
- Check file size limits and image dimensions
- Re-run `make rootfs-ls` to confirm files were written
