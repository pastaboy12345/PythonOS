try:
    import graphics
except Exception:
    graphics = None

try:
    import fs
except Exception:
    fs = None

try:
    import inputdev
except Exception:
    inputdev = None


TOP_BAR_H = 20
BOTTOM_BAR_H = 20
PAN_STEP = 18
MAX_SCALE = 6


def _is_image_name(name):
    if not name:
        return False
    lower = name.lower()
    return lower.endswith(".pim") or lower.endswith(".bmp") or lower.endswith(".png")


def _collect_images():
    if fs is None:
        return []

    out = []
    try:
        entries = fs.ls()
    except Exception:
        return out

    for item in entries:
        try:
            name = item[0]
        except Exception:
            continue
        if _is_image_name(name):
            out.append(name)

    out.sort()
    return out


def _draw_image(path, x, y, scale):
    if graphics is None:
        return False
    try:
        if hasattr(graphics, "draw_image"):
            return bool(graphics.draw_image(path, x, y, scale))
        return bool(graphics.image(path, x, y, scale))
    except Exception:
        return False


def _image_info(path):
    if graphics is None:
        return None
    try:
        return graphics.image_info(path)
    except Exception:
        return None


def _center_for_image(screen_w, screen_h, info, scale):
    if info is None:
        return 12, TOP_BAR_H + 12

    img_w = int(info[0]) * scale
    img_h = int(info[1]) * scale
    usable_h = screen_h - TOP_BAR_H - BOTTOM_BAR_H
    x = (screen_w - img_w) // 2
    y = TOP_BAR_H + (usable_h - img_h) // 2
    return x, y


def _draw_ui(screen_w, screen_h, filename, index, count, scale, pan_x, pan_y, info, ok):
    graphics.clear(9, 13, 19)
    graphics.rect(0, 0, screen_w, TOP_BAR_H, 18, 28, 42)
    graphics.rect(0, screen_h - BOTTOM_BAR_H, screen_w, BOTTOM_BAR_H, 18, 28, 42)

    title = "Image Viewer [" + str(index + 1) + "/" + str(count) + "] " + filename
    graphics.text(6, 6, title, 222, 235, 252, 1)

    if info is not None:
        meta = (
            str(int(info[0]))
            + "x"
            + str(int(info[1]))
            + " ch="
            + str(int(info[2]))
            + " scale="
            + str(scale)
            + " pan="
            + str(pan_x)
            + ","
            + str(pan_y)
        )
    else:
        meta = "unknown image format"

    help_text = "Left/Right: prev/next  IJKL/WASD: pan  +/-: zoom  Home: center  Q: quit"
    graphics.text(6, screen_h - BOTTOM_BAR_H + 5, help_text, 176, 194, 216, 1)
    graphics.text(6, TOP_BAR_H + 2, meta, 160, 186, 216, 1)

    if not ok:
        graphics.text(6, TOP_BAR_H + 16, "decode failed", 255, 128, 128, 1)


def image_viewer_main(start_path=None):
    if graphics is None or fs is None or inputdev is None:
        print("viewer unavailable")
        return
    if not graphics.available():
        print("viewer requires framebuffer graphics")
        return

    files = _collect_images()
    if not files:
        print("viewer: no images found (.pim/.bmp/.png)")
        return

    index = 0
    if start_path:
        i = 0
        while i < len(files):
            if files[i] == start_path:
                index = i
                break
            i += 1

    size = graphics.size()
    screen_w = int(size[0])
    screen_h = int(size[1])

    scale = 1
    info = _image_info(files[index])
    pan_x, pan_y = _center_for_image(screen_w, screen_h, info, scale)
    needs_redraw = True

    graphics.cursor(False)
    try:
        while True:
            if needs_redraw:
                current = files[index]
                _draw_ui(screen_w, screen_h, current, index, len(files), scale, pan_x, pan_y, info, True)
                ok = _draw_image(current, pan_x, pan_y, scale)
                if not ok:
                    graphics.text(6, TOP_BAR_H + 16, "decode failed", 255, 128, 128, 1)
                needs_redraw = False

            key = inputdev.poll_key()
            if key is None:
                inputdev.sleep_ms(4)
                continue

            if key == "q" or key == "Q" or key == "ESC":
                break

            if key == "RIGHT":
                index = (index + 1) % len(files)
                info = _image_info(files[index])
                pan_x, pan_y = _center_for_image(screen_w, screen_h, info, scale)
                needs_redraw = True
                continue

            if key == "LEFT":
                index = (index - 1) % len(files)
                info = _image_info(files[index])
                pan_x, pan_y = _center_for_image(screen_w, screen_h, info, scale)
                needs_redraw = True
                continue

            if key == "+" or key == "=" or key == "UP":
                if scale < MAX_SCALE:
                    scale += 1
                    pan_x, pan_y = _center_for_image(screen_w, screen_h, info, scale)
                    needs_redraw = True
                continue

            if key == "-" or key == "_" or key == "DOWN":
                if scale > 1:
                    scale -= 1
                    pan_x, pan_y = _center_for_image(screen_w, screen_h, info, scale)
                    needs_redraw = True
                continue

            if key == "HOME" or key == "r" or key == "R":
                pan_x, pan_y = _center_for_image(screen_w, screen_h, info, scale)
                needs_redraw = True
                continue

            if key == "w" or key == "W" or key == "i" or key == "I":
                pan_y -= PAN_STEP
                needs_redraw = True
                continue

            if key == "s" or key == "S" or key == "k" or key == "K":
                pan_y += PAN_STEP
                needs_redraw = True
                continue

            if key == "a" or key == "A" or key == "j" or key == "J":
                pan_x -= PAN_STEP
                needs_redraw = True
                continue

            if key == "d" or key == "D" or key == "l" or key == "L":
                pan_x += PAN_STEP
                needs_redraw = True
                continue
    finally:
        graphics.cursor(True)
        graphics.clear(0, 0, 0)

    print("viewer: returned to shell")
