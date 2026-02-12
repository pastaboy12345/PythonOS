#!/usr/bin/env python3
import argparse
import os
import struct
import sys
from dataclasses import dataclass


FS_MAGIC = 0x31534650  # "PFS1"
FS_VERSION = 1

FS_SECTOR_SIZE = 512
FS_MAX_FILES = 8
FS_MAX_NAME_LEN = 63
FS_MAX_FILE_SIZE = 5 * 1024 * 1024
FS_FILE_SECTORS = FS_MAX_FILE_SIZE // FS_SECTOR_SIZE

FS_DIR_ENTRY_SIZE = 128
FS_ENTRIES_PER_SECTOR = FS_SECTOR_SIZE // FS_DIR_ENTRY_SIZE
FS_DIR_SECTORS = FS_MAX_FILES // FS_ENTRIES_PER_SECTOR

FS_ROOT_START_LBA = 2048
FS_SUPER_LBA = FS_ROOT_START_LBA
FS_DIR_START_LBA = FS_SUPER_LBA + 1
FS_DATA_START_LBA = FS_DIR_START_LBA + FS_DIR_SECTORS
FS_TOTAL_SECTORS = 1 + FS_DIR_SECTORS + (FS_MAX_FILES * FS_FILE_SECTORS)


@dataclass
class Entry:
    used: bool
    name: str
    size: int


class RootFS:
    def __init__(self, image_path: str) -> None:
        self.image_path = image_path
        self.fp = None
        self.entries = [Entry(False, "", 0) for _ in range(FS_MAX_FILES)]

    def __enter__(self):
        self.fp = open(self.image_path, "r+b")
        self._ensure_capacity()
        self._load_or_format()
        return self

    def __exit__(self, exc_type, exc, tb):
        if self.fp is not None:
            self.fp.close()
            self.fp = None

    def _ensure_capacity(self) -> None:
        assert self.fp is not None
        need_size = (FS_ROOT_START_LBA + FS_TOTAL_SECTORS) * FS_SECTOR_SIZE
        self.fp.seek(0, os.SEEK_END)
        size = self.fp.tell()
        if size < need_size:
            raise RuntimeError(
                f"image too small: {size} bytes, need at least {need_size} bytes"
            )

    def _sector_offset(self, lba: int) -> int:
        return lba * FS_SECTOR_SIZE

    def _read_sector(self, lba: int) -> bytes:
        assert self.fp is not None
        self.fp.seek(self._sector_offset(lba))
        data = self.fp.read(FS_SECTOR_SIZE)
        if len(data) != FS_SECTOR_SIZE:
            raise RuntimeError(f"short read at LBA {lba}")
        return data

    def _write_sector(self, lba: int, data: bytes) -> None:
        assert self.fp is not None
        if len(data) != FS_SECTOR_SIZE:
            raise RuntimeError("sector write must be exactly 512 bytes")
        self.fp.seek(self._sector_offset(lba))
        self.fp.write(data)

    def _superblock_valid(self) -> bool:
        sb = self._read_sector(FS_SUPER_LBA)
        fields = struct.unpack_from("<9I", sb, 0)
        return fields == (
            FS_MAGIC,
            FS_VERSION,
            FS_MAX_FILES,
            FS_MAX_FILE_SIZE,
            FS_FILE_SECTORS,
            FS_DIR_START_LBA,
            FS_DIR_SECTORS,
            FS_DATA_START_LBA,
            FS_TOTAL_SECTORS,
        )

    def format(self) -> None:
        sb = bytearray(FS_SECTOR_SIZE)
        struct.pack_into(
            "<9I",
            sb,
            0,
            FS_MAGIC,
            FS_VERSION,
            FS_MAX_FILES,
            FS_MAX_FILE_SIZE,
            FS_FILE_SECTORS,
            FS_DIR_START_LBA,
            FS_DIR_SECTORS,
            FS_DATA_START_LBA,
            FS_TOTAL_SECTORS,
        )
        self._write_sector(FS_SUPER_LBA, bytes(sb))

        zero_sector = bytes(FS_SECTOR_SIZE)
        for i in range(FS_DIR_SECTORS):
            self._write_sector(FS_DIR_START_LBA + i, zero_sector)

        self.entries = [Entry(False, "", 0) for _ in range(FS_MAX_FILES)]

    def _load_or_format(self) -> None:
        if not self._superblock_valid():
            self.format()
            return
        self._load_entries()

    def _load_entries(self) -> None:
        entries: list[Entry] = []
        for sector in range(FS_DIR_SECTORS):
            data = self._read_sector(FS_DIR_START_LBA + sector)
            for slot in range(FS_ENTRIES_PER_SECTOR):
                off = slot * FS_DIR_ENTRY_SIZE
                used = (data[off + 0] & 1) != 0
                size = struct.unpack_from("<I", data, off + 4)[0]
                raw_name = data[off + 8 : off + 8 + FS_MAX_NAME_LEN]
                nul = raw_name.find(b"\x00")
                if nul >= 0:
                    raw_name = raw_name[:nul]
                name = raw_name.decode("ascii", errors="ignore")

                if not used or size > FS_MAX_FILE_SIZE:
                    entries.append(Entry(False, "", 0))
                else:
                    entries.append(Entry(True, name, int(size)))

        if len(entries) != FS_MAX_FILES:
            raise RuntimeError("invalid directory shape")
        self.entries = entries

    def _flush_entries(self) -> None:
        idx = 0
        for sector in range(FS_DIR_SECTORS):
            buf = bytearray(FS_SECTOR_SIZE)
            for slot in range(FS_ENTRIES_PER_SECTOR):
                e = self.entries[idx]
                off = slot * FS_DIR_ENTRY_SIZE
                if e.used:
                    buf[off + 0] = 1
                    struct.pack_into("<I", buf, off + 4, e.size)
                    name_bytes = e.name.encode("ascii")
                    if len(name_bytes) > FS_MAX_NAME_LEN:
                        name_bytes = name_bytes[:FS_MAX_NAME_LEN]
                    buf[off + 8 : off + 8 + len(name_bytes)] = name_bytes
                    buf[off + 8 + len(name_bytes)] = 0
                idx += 1
            self._write_sector(FS_DIR_START_LBA + sector, bytes(buf))

    def list_entries(self) -> list[Entry]:
        return [e for e in self.entries if e.used]

    def _normalize_name(self, name: str) -> str:
        while name.startswith("/"):
            name = name[1:]
        if not name:
            raise RuntimeError("invalid empty destination name")
        if "/" in name:
            raise RuntimeError("nested paths are not supported")
        if len(name) > FS_MAX_NAME_LEN:
            raise RuntimeError(
                f"name too long ({len(name)}), max is {FS_MAX_NAME_LEN}"
            )
        try:
            name.encode("ascii")
        except UnicodeEncodeError as exc:
            raise RuntimeError("destination name must be ASCII") from exc
        return name

    def _find_index(self, name: str) -> int:
        for i, e in enumerate(self.entries):
            if e.used and e.name == name:
                return i
        return -1

    def _find_free_index(self) -> int:
        for i, e in enumerate(self.entries):
            if not e.used:
                return i
        return -1

    def put_bytes(self, dest_name: str, payload: bytes) -> None:
        name = self._normalize_name(dest_name)
        size = len(payload)
        if size > FS_MAX_FILE_SIZE:
            raise RuntimeError(
                f"file too large: {size} bytes, max is {FS_MAX_FILE_SIZE} bytes"
            )

        idx = self._find_index(name)
        if idx < 0:
            idx = self._find_free_index()
            if idx < 0:
                raise RuntimeError("rootfs full (no free directory entries)")

        needed_sectors = (size + FS_SECTOR_SIZE - 1) // FS_SECTOR_SIZE
        base_lba = FS_DATA_START_LBA + idx * FS_FILE_SECTORS

        for s in range(needed_sectors):
            start = s * FS_SECTOR_SIZE
            chunk = payload[start : start + FS_SECTOR_SIZE]
            if len(chunk) < FS_SECTOR_SIZE:
                chunk = chunk + (b"\x00" * (FS_SECTOR_SIZE - len(chunk)))
            self._write_sector(base_lba + s, chunk)

        self.entries[idx] = Entry(True, name, size)
        self._flush_entries()

    def remove(self, dest_name: str) -> None:
        name = self._normalize_name(dest_name)
        idx = self._find_index(name)
        if idx < 0:
            raise RuntimeError(f"not found: {name}")
        self.entries[idx] = Entry(False, "", 0)
        self._flush_entries()


def cmd_ls(args: argparse.Namespace) -> int:
    with RootFS(args.image) as fs:
        for e in fs.list_entries():
            print(f"{e.name}\t{e.size}")
    return 0


def cmd_put(args: argparse.Namespace) -> int:
    host_paths = args.files
    if args.name and len(host_paths) != 1:
        raise RuntimeError("--name can only be used with a single source file")

    with RootFS(args.image) as fs:
        for path in host_paths:
            with open(path, "rb") as fp:
                data = fp.read()
            dest = args.name if args.name else os.path.basename(path)
            host_fmt = sniff_format(data)
            ext = os.path.splitext(dest)[1].lower()
            if ext in (".png", ".bmp") and host_fmt not in ("unknown", ext[1:]):
                print(
                    f"warning: {path} looks like {host_fmt.upper()} but destination name is {dest}",
                    file=sys.stderr,
                )
            fs.put_bytes(dest, data)
            print(f"wrote {dest} ({len(data)} bytes)")
    return 0


def cmd_rm(args: argparse.Namespace) -> int:
    with RootFS(args.image) as fs:
        for name in args.names:
            fs.remove(name)
            print(f"removed {name}")
    return 0


def cmd_format(args: argparse.Namespace) -> int:
    with RootFS(args.image) as fs:
        fs.format()
    print("formatted rootfs")
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="PythonOS rootfs host-side tool")
    sub = p.add_subparsers(dest="command", required=True)

    p_ls = sub.add_parser("ls", help="list files in rootfs")
    p_ls.add_argument("image", help="path to rootfs image")
    p_ls.set_defaults(func=cmd_ls)

    p_put = sub.add_parser("put", help="copy one or more host files into rootfs")
    p_put.add_argument("image", help="path to rootfs image")
    p_put.add_argument("files", nargs="+", help="host files to copy")
    p_put.add_argument("--name", help="destination filename for single-file copy")
    p_put.set_defaults(func=cmd_put)

    p_rm = sub.add_parser("rm", help="remove files from rootfs")
    p_rm.add_argument("image", help="path to rootfs image")
    p_rm.add_argument("names", nargs="+", help="rootfs filenames to remove")
    p_rm.set_defaults(func=cmd_rm)

    p_fmt = sub.add_parser("format", help="format rootfs image")
    p_fmt.add_argument("image", help="path to rootfs image")
    p_fmt.set_defaults(func=cmd_format)

    return p


def sniff_format(data: bytes) -> str:
    if len(data) >= 4 and data[:4] == b"PIM1":
        return "pim"
    if len(data) >= 8 and data[:8] == b"\x89PNG\r\n\x1a\n":
        return "png"
    if len(data) >= 2 and data[:2] == b"BM":
        return "bmp"
    if len(data) >= 3 and data[:3] == b"\xff\xd8\xff":
        return "jpg"
    return "unknown"


def main() -> int:
    parser = build_parser()
    args = parser.parse_args()
    try:
        return args.func(args)
    except Exception as exc:  # pylint: disable=broad-except
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
