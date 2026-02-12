# colorlib.py
# MicroPython-safe modern color library (Truecolor ANSI)

class Color:
    # Core
    RESET = "\x1b[0m"
    BOLD = "\x1b[1m"
    DIM = "\x1b[2m"
    ITALIC = "\x1b[3m"
    UNDERLINE = "\x1b[4m"

    # Modern palette (Nord / VS Code inspired)
    BLACK   = "\x1b[38;2;46;52;64m"
    RED     = "\x1b[38;2;191;97;106m"
    GREEN   = "\x1b[38;2;163;190;140m"
    YELLOW  = "\x1b[38;2;235;203;139m"
    BLUE    = "\x1b[38;2;129;161;193m"
    MAGENTA = "\x1b[38;2;180;142;173m"
    CYAN    = "\x1b[38;2;136;192;208m"
    WHITE   = "\x1b[38;2;216;222;233m"

    GRAY    = "\x1b[38;2;136;145;170m"
    ORANGE  = "\x1b[38;2;208;135;112m"


def rgb(r, g, b):
    # No f-strings (MicroPython-safe)
    return "\x1b[38;2;%d;%d;%dm" % (r, g, b)


def bg_rgb(r, g, b):
    return "\x1b[48;2;%d;%d;%dm" % (r, g, b)


class Theme:
    INFO   = Color.BLUE
    OK     = Color.GREEN
    WARN   = Color.YELLOW
    ERROR  = Color.RED
    DEBUG  = Color.MAGENTA
    MUTED  = Color.GRAY
    PROMPT = Color.CYAN
    TITLE  = Color.BOLD + Color.WHITE


_COLOR_MAP = {
    "black": Color.BLACK,
    "red": Color.RED,
    "green": Color.GREEN,
    "yellow": Color.YELLOW,
    "blue": Color.BLUE,
    "magenta": Color.MAGENTA,
    "cyan": Color.CYAN,
    "white": Color.WHITE,
    "gray": Color.GRAY,
    "orange": Color.ORANGE,

    "bold": Color.BOLD,
    "dim": Color.DIM,
    "italic": Color.ITALIC,
    "underline": Color.UNDERLINE,
}


def color_by_name(name):
    if not name:
        return None
    return _COLOR_MAP.get(name.lower())


def colorize(text, *codes):
    out = ""
    for c in codes:
        out += c
    return out + str(text) + Color.RESET


def cprint(text, *codes):
    print(colorize(text, *codes))


# Convenience helpers
def info(text):
    cprint(text, Theme.INFO)

def ok(text):
    cprint(text, Theme.OK)

def warn(text):
    cprint(text, Theme.WARN)

def error(text):
    cprint(text, Theme.ERROR)

def debug(text):
    cprint(text, Theme.DEBUG)

def muted(text):
    cprint(text, Theme.MUTED) 