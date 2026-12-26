#!/usr/bin/env python3
"""Export eenk's built-in Literata EpdFont C headers to compact 1-bit .epdfont files."""

import os
import re
import struct
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC_DIR = os.path.join(REPO_ROOT, "deps", "eenk", "lib", "EpdFont", "src", "builtinFonts")
OUT_DIR = os.path.join(REPO_ROOT, "eenk.crosspoint-plugin", "fonts")

FONTS = [
    ("literata_medium_2b.h", "serif.epdfont"),
    ("literata_medium_bold_2b.h", "serif-bold.epdfont"),
    ("literata_medium_italic_2b.h", "serif-italic.epdfont"),
    ("literata_small_2b.h", "serif-small.epdfont"),
    ("literata_small_bold_2b.h", "serif-small-bold.epdfont"),
    ("literata_small_italic_2b.h", "serif-small-italic.epdfont"),
]

TWO_BIT_THRESHOLD = 2


def parse_header(path):
    with open(path, "r", encoding="utf-8") as f:
        text = f.read()

    bm_match = re.search(r"Bitmaps\[\d*\]\s*=\s*\{(.*?)\};", text, re.S)
    if not bm_match:
        raise ValueError(f"Missing Bitmaps array in {path}")
    bitmaps_2b = bytes(int(h, 16) for h in re.findall(r"0x[0-9a-fA-F]+", bm_match.group(1)))

    gl_match = re.search(r"Glyphs\[\d*\]\s*=\s*\{(.*?)\};", text, re.S)
    if not gl_match:
        raise ValueError(f"Missing Glyphs array in {path}")
    glyphs = [
        tuple(int(v) for v in m)
        for m in re.findall(
            r"\{\s*(-?\d+),\s*(-?\d+),\s*(-?\d+),\s*(-?\d+),\s*(-?\d+),\s*(-?\d+),\s*(-?\d+)\s*\}",
            gl_match.group(1),
        )
    ]

    iv_match = re.search(r"Intervals\[\d*\]\s*=\s*\{(.*?)\};", text, re.S)
    if not iv_match:
        raise ValueError(f"Missing Intervals array in {path}")
    intervals = [
        tuple(int(v, 0) for v in m)
        for m in re.findall(
            r"\{\s*(0x[0-9a-fA-F]+|\d+),\s*(0x[0-9a-fA-F]+|\d+),\s*(\d+)\s*\}",
            iv_match.group(1),
        )
    ]

    fd_match = re.search(
        r"const\s+EpdFontData\s+\w+\s*=\s*\{\s*\w+,\s*\w+,\s*\w+,\s*(\d+),\s*(\d+),\s*(-?\d+),\s*(-?\d+),\s*(true|false)\s*\};",
        text,
        re.S,
    )
    if not fd_match:
        raise ValueError(f"Missing EpdFontData struct in {path}")

    iv_count = int(fd_match.group(1))
    advance_y = int(fd_match.group(2))
    ascender = int(fd_match.group(3))
    descender = int(fd_match.group(4))
    is_2bit = fd_match.group(5) == "true"

    if iv_count != len(intervals):
        raise ValueError(f"Interval count mismatch in {path}: {iv_count} vs {len(intervals)}")

    return bitmaps_2b, glyphs, intervals, advance_y, ascender, descender, is_2bit


def convert_to_1bit_epdfont(src_path, dst_path):
    src_bm, glyphs, intervals, advance_y, ascender, descender, is_2bit = parse_header(src_path)

    out_bm = bytearray()
    out_glyphs = []

    for (w, h, adv_x, left, top, data_len, data_off) in glyphs:
        if w == 0 or h == 0 or data_len == 0:
            out_glyphs.append((w, h, adv_x, left, top, 0, len(out_bm)))
            continue

        num_pixels = w * h
        out_len = (num_pixels + 7) // 8
        packed = bytearray(out_len)

        for p in range(num_pixels):
            if is_2bit:
                bi = data_off + (p >> 2)
                if bi < len(src_bm):
                    shift = (3 - (p & 3)) * 2
                    level = (src_bm[bi] >> shift) & 0x3
                    ink = level >= TWO_BIT_THRESHOLD
                else:
                    ink = False
            else:
                bi = data_off + (p >> 3)
                ink = ((src_bm[bi] >> (7 - (p & 7))) & 1) != 0 if bi < len(src_bm) else False
            if ink:
                packed[p >> 3] |= 0x80 >> (p & 7)

        new_off = len(out_bm)
        out_bm.extend(packed)
        out_glyphs.append((w, h, adv_x, left, top, out_len, new_off))

    header = struct.pack("<IHHQ", 0x46445045, 1, 0, 0)  # magic="EPDF", ver=1, flags=0 (1-bit)
    metrics = struct.pack(
        "<BBhhIII",
        advance_y,
        0,
        ascender,
        descender,
        len(intervals),
        len(out_glyphs),
        len(out_bm),
    )

    iv_bytes = bytearray()
    for first, last, off in intervals:
        iv_bytes.extend(struct.pack("<III", first, last, off))

    gl_bytes = bytearray()
    for (w, h, adv_x, left, top, dlen, doff) in out_glyphs:
        gl_bytes.extend(struct.pack("<BBBBhhHI", w, h, adv_x, 0, left, top, dlen, doff))

    os.makedirs(os.path.dirname(dst_path), exist_ok=True)
    with open(dst_path, "wb") as f:
        f.write(header)
        f.write(metrics)
        f.write(iv_bytes)
        f.write(gl_bytes)
        f.write(out_bm)

    return len(header) + len(metrics) + len(iv_bytes) + len(gl_bytes) + len(out_bm), len(out_glyphs)


def main():
    src_dir = sys.argv[1] if len(sys.argv) > 1 else SRC_DIR
    for src_name, dst_name in FONTS:
        src = os.path.join(src_dir, src_name)
        dst = os.path.join(OUT_DIR, dst_name)
        sz, ng = convert_to_1bit_epdfont(src, dst)
        print(f"  {dst_name:28s} {sz:6d} bytes ({ng} glyphs)")


if __name__ == "__main__":
    main()
