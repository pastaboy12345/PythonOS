#!/usr/bin/env python3
import pathlib
import sys


def write_array(out_file, symbol, path):
    data = pathlib.Path(path).read_bytes()
    out_file.write(f"/* Embedded from {path} */\n")
    out_file.write(f"static const char {symbol}[] = {{\n")

    line = "    "
    count = 0
    for byte in data:
        line += f"0x{byte:02x}, "
        count += 1
        if count == 12:
            out_file.write(line + "\n")
            line = "    "
            count = 0

    line += "0x00,\n"
    out_file.write(line)
    out_file.write("};\n\n")


def parse_mapping(spec):
    split = spec.find("=")
    if split <= 0 or split == len(spec) - 1:
        raise ValueError(f"invalid mapping: {spec}")
    return spec[:split], spec[split + 1:]


def main():
    if len(sys.argv) < 3:
        print("usage: embed_py.py <output.h> <symbol=file.py> [...]", file=sys.stderr)
        return 2

    output_path = pathlib.Path(sys.argv[1])
    mappings = [parse_mapping(spec) for spec in sys.argv[2:]]

    output_path.parent.mkdir(parents=True, exist_ok=True)
    with output_path.open("w", encoding="ascii", newline="\n") as out_file:
        out_file.write("/* Auto-generated. Do not edit manually. */\n\n")
        for symbol, path in mappings:
            write_array(out_file, symbol, path)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
