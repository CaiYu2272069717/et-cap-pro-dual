#!/usr/bin/env python3
"""Inspect and unpack all entries (streams, CSVs, reports, metadata) from an XDCLAB .xdc archive."""

import argparse
import pathlib
import struct
import sys
import zlib

HEADER_FMT = "<4sHHI I Q Q Q Q"
HEADER_SIZE = 48
DIR_RECORD_FMT = "<H H I Q Q I I"
DIR_RECORD_SIZE = 32


def parse_xdc_directory(fh):
    fh.seek(0, 2)
    file_size = fh.tell()
    if file_size < HEADER_SIZE:
        raise ValueError("File is smaller than 48-byte XDC header.")
    fh.seek(0)
    header = fh.read(HEADER_SIZE)
    magic, major, minor, flags, entry_count, manifest_off, manifest_size, dir_off, dir_size = (
        struct.unpack(HEADER_FMT, header)
    )
    if magic != b"XDC1":
        raise ValueError(f"Unknown XDC magic: {magic!r}")
    if (major, minor) != (1, 0):
        raise ValueError(f"Unsupported XDC version: {major}.{minor}")
    if dir_off + dir_size != file_size:
        raise ValueError("XDC directory does not span to end of file.")

    fh.seek(dir_off)
    remaining = dir_size
    entries = []
    for _ in range(entry_count):
        if remaining < DIR_RECORD_SIZE:
            raise ValueError("Truncated XDC directory record.")
        rec = fh.read(DIR_RECORD_SIZE)
        remaining -= DIR_RECORD_SIZE
        name_len, media_type, entry_flags, offset, size, crc32, reserved = struct.unpack(
            DIR_RECORD_FMT, rec
        )
        if name_len == 0 or name_len > remaining:
            raise ValueError("Truncated XDC entry name.")
        name = fh.read(name_len).decode("utf-8")
        remaining -= name_len
        if "/" in name or "\\" in name or ".." in name or "\x00" in name:
            raise ValueError(f"Unsafe XDC entry name: {name!r}")
        entries.append(
            {
                "name": name,
                "offset": offset,
                "size": size,
                "crc32": crc32,
            }
        )
    return entries


def extract_entry(fh, entry, dst_path: pathlib.Path, verify_crc: bool = True) -> None:
    fh.seek(entry["offset"])
    remaining = entry["size"]
    crc = 0
    dst_path.parent.mkdir(parents=True, exist_ok=True)
    with dst_path.open("wb") as out:
        while remaining > 0:
            chunk = fh.read(min(1024 * 1024, remaining))
            if not chunk:
                raise EOFError(f"Unexpected EOF while reading {entry['name']}")
            out.write(chunk)
            if verify_crc:
                crc = zlib.crc32(chunk, crc)
            remaining -= len(chunk)
    if verify_crc and (crc & 0xFFFFFFFF) != entry["crc32"]:
        raise ValueError(
            f"CRC32 mismatch for {entry['name']}: expected 0x{entry['crc32']:08x}, "
            f"got 0x{crc & 0xFFFFFFFF:08x}"
        )


def main() -> int:
    parser = argparse.ArgumentParser(description="List or unpack an XDCLAB .xdc archive")
    parser.add_argument("xdc_file", type=pathlib.Path, help="Path to .xdc file")
    parser.add_argument(
        "-o",
        "--out",
        type=pathlib.Path,
        default=None,
        help="Output directory (default: <xdc_stem>_unpacked next to the .xdc file)",
    )
    parser.add_argument("--list", action="store_true", help="Only list entries without extracting")
    parser.add_argument(
        "--only",
        nargs="*",
        default=None,
        help="Optional list of specific entry names to extract (e.g. data.csv quality_report.html)",
    )
    parser.add_argument("--no-crc", action="store_true", help="Skip CRC32 verification")
    args = parser.parse_args()

    with args.xdc_file.open("rb") as fh:
        entries = parse_xdc_directory(fh)
        if args.list:
            for e in entries:
                print(f"{e['name']:<36} {e['size']:>12} bytes  crc32=0x{e['crc32']:08x}")
            return 0

        out_dir = args.out or args.xdc_file.with_name(args.xdc_file.stem + "_unpacked")
        selected = set(args.only) if args.only else None
        count = 0
        for e in entries:
            if selected is not None and e["name"] not in selected:
                continue
            dst = out_dir / e["name"]
            extract_entry(fh, e, dst, verify_crc=not args.no_crc)
            print(f"Extracted {e['name']} ({e['size']} bytes) -> {dst}")
            count += 1
        print(f"Done: {count} file(s) unpacked into {out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
