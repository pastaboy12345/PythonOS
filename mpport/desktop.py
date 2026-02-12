try:
    import wm
except Exception:
    wm = None

try:
    import inputdev
except Exception:
    inputdev = None

try:
    import fs
except Exception:
    fs = None


def _term_help(win_id):
    wm.term_write(win_id, "help echo clear ls cat open")
    wm.term_write(win_id, "open terminal|files|demo")


def _term_ls(win_id):
    if fs is None:
        wm.term_write(win_id, "fs unavailable")
        return

    try:
        entries = fs.ls()
    except Exception:
        wm.term_write(win_id, "ls failed")
        return

    if not entries:
        wm.term_write(win_id, "(empty)")
        return

    i = 0
    while i < len(entries) and i < 20:
        item = entries[i]
        wm.term_write(win_id, item[0] + "  " + str(item[1]) + " B")
        i += 1

    if len(entries) > 20:
        wm.term_write(win_id, "... " + str(len(entries) - 20) + " more")


def _term_cat(win_id, path):
    if path == "":
        wm.term_write(win_id, "usage: cat <file>")
        return
    if fs is None:
        wm.term_write(win_id, "fs unavailable")
        return

    try:
        data = fs.read(path)
    except Exception:
        wm.term_write(win_id, "read failed")
        return

    lines = data.split("\n")
    i = 0
    while i < len(lines) and i < 24:
        wm.term_write(win_id, lines[i])
        i += 1
    if len(lines) > 24:
        wm.term_write(win_id, "... truncated")


def _term_open(win_id, arg):
    if arg != "terminal" and arg != "files" and arg != "demo":
        wm.term_write(win_id, "usage: open terminal|files|demo")
        return
    wm.open(arg)
    wm.term_write(win_id, "opened " + arg)


def _handle_terminal_command(win_id, line):
    text = line.strip()
    if text == "":
        return

    split_at = text.find(" ")
    if split_at < 0:
        name = text
        rest = ""
    else:
        name = text[:split_at]
        rest = text[split_at + 1:].strip()

    if name == "help":
        _term_help(win_id)
        return
    if name == "echo":
        wm.term_write(win_id, rest)
        return
    if name == "clear":
        wm.term_clear(win_id)
        return
    if name == "ls":
        _term_ls(win_id)
        return
    if name == "cat":
        _term_cat(win_id, rest)
        return
    if name == "open":
        _term_open(win_id, rest)
        return

    wm.term_write(win_id, "unknown command: " + name)


def desktop_main():
    if wm is None:
        print("desktop unavailable")
        return

    if not wm.available():
        print("desktop requires framebuffer graphics")
        return

    wm.start()
    wm.open("terminal")

    try:
        while True:
            event = wm.poll()
            if event is None:
                if inputdev is not None:
                    inputdev.sleep_ms(2)
                continue

            kind = event[0]
            if kind == "quit":
                break

            if kind == "terminal_enter":
                win_id = event[1]
                cmd = event[2]
                _handle_terminal_command(win_id, cmd)
    finally:
        wm.stop()

    print("desktop: returned to shell")
