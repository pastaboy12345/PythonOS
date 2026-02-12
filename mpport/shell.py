try:
    import graphics
except Exception:
    graphics = None

try:
    import fs
except Exception:
    fs = None


def _banner():
    try:
        cprint("PythonOS MicroPython shell", Color.CYAN)
        cprint("Type 'help' for commands", Color.YELLOW)
    except Exception:
        print("PythonOS MicroPython shell")
        print("Type 'help' for commands")


def _prompt():
    try:
        return colorize("pyos> ", Color.GREEN)
    except Exception:
        return "pyos> "


def _help():
    print("help, echo <text>, clear, py <expr>, exec <code>, color <name> <text>, gfx <cmd>, fs <cmd>, desktop, viewer [file], exit")
    print("colors: black red green yellow blue magenta cyan white bold")
    print("gfx: info, clear r g b, pixel x y r g b, rect x y w h r g b, line x0 y0 x1 y1 r g b, demo")
    print("gfx api: graphics.bitmap(x, y, w, h, bits, r, g, b[, scale])")
    print("gfx api: graphics.image(path, x, y[, scale]), graphics.draw_image(path, x, y[, scale]), graphics.image_info(path)")
    print("gfx api: graphics.clip(x, y, w, h), graphics.clip_reset()")
    print("gfx api: graphics.overlay_capture(x, y, w, h), graphics.overlay_restore()")
    print("fs: ls, cat <file>, write <file> <text>, append <file> <text>, rm <file>, run <file>, format")
    print("desktop: PS/2 mouse move + left-click, arrows/WASD/IJKL move, Enter click, Tab focus, X close, Q quit")
    print("viewer: opens image viewer app for .pim/.bmp/.png files")
    print("rootfs image assets: bootlogo.pim, wallpaper.pim, cursor.pim")


def _clear():
    i = 0
    while i < 25:
        print("")
        i += 1


def _color_cmd(rest):
    split_at = rest.find(" ")
    if split_at < 0:
        print("usage: color <name> <text>")
        return

    name = rest[:split_at]
    text = rest[split_at + 1:]
    code = color_by_name(name)
    if code is None:
        print("error: unknown color")
        return
    print(colorize(text, code))


def _to_int(text):
    try:
        return int(text)
    except Exception:
        return None


def _split_once(text):
    split_at = text.find(" ")
    if split_at < 0:
        return text, ""
    return text[:split_at], text[split_at + 1:]


def _fs_cmd(rest, g):
    if fs is None:
        print("fs unavailable")
        return

    parts = rest.split()
    if not parts:
        print("usage: fs <ls|cat|write|append|rm|run|format> ...")
        return

    cmd = parts[0]
    payload = rest[len(cmd):].strip()

    if cmd == "ls":
        entries = fs.ls()
        if not entries:
            print("(empty)")
            return
        for item in entries:
            print(item[0], item[1], "B")
        return

    if cmd == "cat":
        if not payload:
            print("usage: fs cat <file>")
            return
        print(fs.read(payload))
        return

    if cmd == "write":
        path, text = _split_once(payload)
        if not path:
            print("usage: fs write <file> <text>")
            return
        fs.write(path, text)
        return

    if cmd == "append":
        path, text = _split_once(payload)
        if not path:
            print("usage: fs append <file> <text>")
            return
        fs.append(path, text)
        return

    if cmd == "rm":
        if not payload:
            print("usage: fs rm <file>")
            return
        fs.rm(payload)
        return

    if cmd == "run":
        if not payload:
            print("usage: fs run <file>")
            return
        src = fs.read(payload)
        exec(src, g, g)
        return

    if cmd == "format":
        fs.format()
        return

    print("error: unknown fs command")


def _gfx_cmd(rest):
    if graphics is None or not graphics.available():
        print("graphics unavailable")
        return

    parts = rest.split()
    if not parts:
        print("usage: gfx <info|clear|pixel|rect|line|demo> ...")
        return

    cmd = parts[0]

    if cmd == "info":
        size = graphics.size()
        print("graphics:", size[0], "x", size[1])
        return

    if cmd == "clear":
        if len(parts) != 4:
            print("usage: gfx clear r g b")
            return
        r = _to_int(parts[1])
        g = _to_int(parts[2])
        b = _to_int(parts[3])
        if r is None or g is None or b is None:
            print("error: expected integers")
            return
        graphics.clear(r, g, b)
        return

    if cmd == "pixel":
        if len(parts) != 6:
            print("usage: gfx pixel x y r g b")
            return
        x = _to_int(parts[1])
        y = _to_int(parts[2])
        r = _to_int(parts[3])
        g = _to_int(parts[4])
        b = _to_int(parts[5])
        if x is None or y is None or r is None or g is None or b is None:
            print("error: expected integers")
            return
        graphics.pixel(x, y, r, g, b)
        return

    if cmd == "rect":
        if len(parts) != 8:
            print("usage: gfx rect x y w h r g b")
            return
        x = _to_int(parts[1])
        y = _to_int(parts[2])
        w = _to_int(parts[3])
        h = _to_int(parts[4])
        r = _to_int(parts[5])
        g = _to_int(parts[6])
        b = _to_int(parts[7])
        if x is None or y is None or w is None or h is None or r is None or g is None or b is None:
            print("error: expected integers")
            return
        graphics.rect(x, y, w, h, r, g, b)
        return

    if cmd == "line":
        if len(parts) != 8:
            print("usage: gfx line x0 y0 x1 y1 r g b")
            return
        x0 = _to_int(parts[1])
        y0 = _to_int(parts[2])
        x1 = _to_int(parts[3])
        y1 = _to_int(parts[4])
        r = _to_int(parts[5])
        g = _to_int(parts[6])
        b = _to_int(parts[7])
        if x0 is None or y0 is None or x1 is None or y1 is None or r is None or g is None or b is None:
            print("error: expected integers")
            return
        graphics.line(x0, y0, x1, y1, r, g, b)
        return

    if cmd == "demo":
        size = graphics.size()
        w = size[0]
        h = size[1]
        graphics.clear(6, 10, 16)
        graphics.rect(0, 0, w, 24, 20, 30, 45)
        graphics.line(0, 0, w - 1, h - 1, 255, 120, 60)
        graphics.line(w - 1, 0, 0, h - 1, 80, 180, 255)
        graphics.rect(w // 4, h // 4, w // 2, h // 2, 35, 90, 180)
        print("gfx demo drawn")
        return

    print("error: unknown gfx command")


def _desktop_cmd(g):
    fn = g.get("desktop_main")
    if fn is None:
        print("desktop unavailable")
        return
    fn()


def _viewer_cmd(g, path):
    fn = g.get("image_viewer_main")
    if fn is None:
        print("viewer unavailable")
        return
    if path:
        fn(path)
    else:
        fn()


def _execute(line, g):
    if line[:3] == "py ":
        src = line[3:]
    elif line[:5] == "exec ":
        src = "!" + line[5:]
    else:
        src = line

    if src and src[0] == "!":
        exec(src[1:], g, g)
        return

    try:
        result = eval(src, g, g)
        if result is not None:
            print(result)
    except SyntaxError:
        exec(src, g, g)


_banner()
g = globals()

while True:
    try:
        line = input(_prompt()).strip()
    except KeyboardInterrupt:
        print("^C")
        continue
    except EOFError:
        print("")
        break

    if not line:
        continue
    if line == "help":
        _help()
        continue
    if line[:5] == "echo ":
        print(line[5:])
        continue
    if line == "ls":
        _fs_cmd("ls", g)
        continue
    if line[:4] == "cat ":
        _fs_cmd("cat " + line[4:], g)
        continue
    if line[:6] == "write ":
        _fs_cmd("write " + line[6:], g)
        continue
    if line[:7] == "append ":
        _fs_cmd("append " + line[7:], g)
        continue
    if line[:3] == "rm ":
        _fs_cmd("rm " + line[3:], g)
        continue
    if line[:4] == "run ":
        _fs_cmd("run " + line[4:], g)
        continue
    if line == "clear":
        _clear()
        continue
    if line == "fs":
        _fs_cmd("ls", g)
        continue
    if line[:3] == "fs ":
        _fs_cmd(line[3:], g)
        continue
    if line[:6] == "color ":
        _color_cmd(line[6:])
        continue
    if line == "gfx":
        _gfx_cmd("info")
        continue
    if line[:4] == "gfx ":
        _gfx_cmd(line[4:])
        continue
    if line == "desktop":
        _desktop_cmd(g)
        continue
    if line == "viewer":
        _viewer_cmd(g, "")
        continue
    if line[:7] == "viewer ":
        _viewer_cmd(g, line[7:].strip())
        continue
    if line == "exit":
        break

    try:
        _execute(line, g)
    except Exception as exc:
        print("error:", exc)
