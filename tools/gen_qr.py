#!/usr/bin/env python3
"""Generate and verify an ISO/IEC 18004 Version 3-M (29x29) QR code header for eenk."""

import os

URL = "https://t0mg.github.io/eenk/"
OUT_HEADER = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "EenkQr.h")

# GF(256) arithmetic with primitive polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x11D)
GF_EXP = [0] * 512
GF_LOG = [0] * 256
_x = 1
for _i in range(255):
    GF_EXP[_i] = _x
    GF_LOG[_x] = _i
    _x <<= 1
    if _x & 0x100:
        _x ^= 0x11D
for _i in range(255, 512):
    GF_EXP[_i] = GF_EXP[_i - 255]


def gf_mul(a, b):
    if a == 0 or b == 0:
        return 0
    return GF_EXP[GF_LOG[a] + GF_LOG[b]]


def rs_generator_poly(nsym):
    g = [1]
    for i in range(nsym):
        ng = [0] * (len(g) + 1)
        alpha = GF_EXP[i]
        for j, coef in enumerate(g):
            ng[j] ^= coef
            ng[j + 1] ^= gf_mul(coef, alpha)
        g = ng
    return g


def rs_encode(data, nsym):
    gen = rs_generator_poly(nsym)
    rem = [0] * nsym
    for b in data:
        factor = b ^ rem[0]
        rem = rem[1:] + [0]
        for j in range(nsym):
            rem[j] ^= gf_mul(gen[j + 1], factor)
    return rem


def rs_verify_syndromes(codewords, nsym):
    # Evaluate polynomial at alpha^0 .. alpha^(nsym-1); all must be 0.
    for i in range(nsym):
        alpha = GF_EXP[i]
        val = 0
        for c in codewords:
            val = gf_mul(val, alpha) ^ c
        if val != 0:
            return False
    return True


def encode_format_bits(ec_bits, mask):
    # ISO 18004 BCH(15, 5) format info with generator 0x537 and XOR mask 0x5412.
    data = (ec_bits << 3) | mask
    rem = data << 10
    for bit in range(14, 9, -1):
        if rem & (1 << bit):
            rem ^= 0x537 << (bit - 10)
    return ((data << 10) | rem) ^ 0x5412


def build_qr_v3_m(payload_bytes):
    # Version 3-M: size=29, 1 block, 44 data codewords, 26 EC codewords, alignment at (22, 22).
    size = 29
    data_cw = 44
    ec_cw = 26
    ec_bits = 0b00  # Level M

    # 1. Encode byte-mode bit stream
    bits = []

    def push_bits(val, n):
        for i in range(n - 1, -1, -1):
            bits.append((val >> i) & 1)

    push_bits(0b0100, 4)  # Byte mode
    push_bits(len(payload_bytes), 8)  # 8-bit char count for Version 1..9
    for b in payload_bytes:
        push_bits(b, 8)
    # Terminator (up to 4 zero bits)
    cap_bits = data_cw * 8
    assert len(bits) <= cap_bits, f"Payload too long for V3-M: {len(bits)} > {cap_bits}"
    push_bits(0, min(4, cap_bits - len(bits)))
    # Pad to byte boundary
    while len(bits) % 8 != 0:
        bits.append(0)
    # Pad codewords 0xEC, 0x11 alternating
    data = []
    for i in range(0, len(bits), 8):
        byte = 0
        for b in bits[i : i + 8]:
            byte = (byte << 1) | b
        data.append(byte)
    pad = [0xEC, 0x11]
    pi = 0
    while len(data) < data_cw:
        data.append(pad[pi])
        pi ^= 1

    ec = rs_encode(data, ec_cw)
    codewords = data + ec
    assert len(codewords) == 70
    assert rs_verify_syndromes(codewords, ec_cw), "RS syndrome check failed!"

    stream_bits = []
    for cw in codewords:
        for i in range(7, -1, -1):
            stream_bits.append((cw >> i) & 1)
    # Version 3 has 7 remainder bits (all 0)
    stream_bits.extend([0] * 7)

    # 2. Place function patterns
    grid = [[0] * size for _ in range(size)]
    func = [[False] * size for _ in range(size)]

    def set_func(r, c, v):
        if 0 <= r < size and 0 <= c < size:
            grid[r][c] = v
            func[r][c] = True

    def place_finder(r0, c0):
        for dr in range(-1, 8):
            for dc in range(-1, 8):
                r, c = r0 + dr, c0 + dc
                if not (0 <= r < size and 0 <= c < size):
                    continue
                if 0 <= dr <= 6 and 0 <= dc <= 6:
                    d = max(abs(dr - 3), abs(dc - 3))
                    v = 1 if d != 2 else 0
                else:
                    v = 0
                set_func(r, c, v)

    place_finder(0, 0)
    place_finder(0, size - 7)
    place_finder(size - 7, 0)

    # Alignment pattern centered at (22, 22)
    for dr in range(-2, 3):
        for dc in range(-2, 3):
            d = max(abs(dr), abs(dc))
            set_func(22 + dr, 22 + dc, 1 if d != 1 else 0)

    # Timing patterns (row 6 and col 6)
    for i in range(8, size - 8):
        v = 1 if (i % 2 == 0) else 0
        set_func(6, i, v)
        set_func(i, 6, v)

    # Dark module at (4*version + 9, 8) = (21, 8)
    set_func(21, 8, 1)

    # Reserve format info cells
    for i in range(9):
        if i != 6:
            set_func(8, i, 0)
            set_func(i, 8, 0)
    for i in range(8):
        set_func(8, size - 1 - i, 0)
    for i in range(7):
        set_func(size - 1 - i, 8, 0)

    # 3. Place data + EC bits in standard upward/downward zigzag
    bi = 0
    col = size - 1
    up = True
    while col > 0:
        if col == 6:
            col -= 1
        rows = range(size - 1, -1, -1) if up else range(size)
        for r in rows:
            for dc in (0, -1):
                c = col + dc
                if not func[r][c]:
                    grid[r][c] = stream_bits[bi]
                    bi += 1
        col -= 2
        up = not up
    assert bi == len(stream_bits), f"Placed {bi} bits, expected {len(stream_bits)}"

    # 4. Evaluate all 8 masks and pick the lowest ISO 18004 penalty score
    mask_fns = [
        lambda r, c: (r + c) % 2 == 0,
        lambda r, c: r % 2 == 0,
        lambda r, c: c % 3 == 0,
        lambda r, c: (r + c) % 3 == 0,
        lambda r, c: ((r // 2) + (c // 3)) % 2 == 0,
        lambda r, c: ((r * c) % 2) + ((r * c) % 3) == 0,
        lambda r, c: (((r * c) % 2) + ((r * c) % 3)) % 2 == 0,
        lambda r, c: (((r + c) % 2) + ((r * c) % 3)) % 2 == 0,
    ]

    def write_format(mat, mask):
        fmt = encode_format_bits(ec_bits, mask)
        # Bit 14 is MSB, bit 0 is LSB.
        # Copy 1 around top-left finder:
        tl_coords = [
            (8, 0), (8, 1), (8, 2), (8, 3), (8, 4), (8, 5), (8, 7), (8, 8),
            (7, 8), (5, 8), (4, 8), (3, 8), (2, 8), (1, 8), (0, 8),
        ]
        # Copy 2 along bottom-left and top-right finders:
        tr_bl_coords = [
            (size - 1, 8), (size - 2, 8), (size - 3, 8), (size - 4, 8),
            (size - 5, 8), (size - 6, 8), (size - 7, 8),
            (8, size - 8), (8, size - 7), (8, size - 6), (8, size - 5),
            (8, size - 4), (8, size - 3), (8, size - 2), (8, size - 1),
        ]
        for idx in range(15):
            bit = (fmt >> (14 - idx)) & 1
            r1, c1 = tl_coords[idx]
            r2, c2 = tr_bl_coords[idx]
            mat[r1][c1] = bit
            mat[r2][c2] = bit

    def penalty(mat):
        score = 0
        # Rule 1: runs of >= 5 same color
        for line in mat + [[mat[r][c] for r in range(size)] for c in range(size)]:
            run = 1
            for i in range(1, size):
                if line[i] == line[i - 1]:
                    run += 1
                    if run == 5:
                        score += 3
                    elif run > 5:
                        score += 1
                else:
                    run = 1
        # Rule 2: 2x2 blocks
        for r in range(size - 1):
            for c in range(size - 1):
                v = mat[r][c]
                if v == mat[r][c + 1] == mat[r + 1][c] == mat[r + 1][c + 1]:
                    score += 3
        # Rule 3: finder-like patterns
        p1 = [1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0]
        p2 = [0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1]
        for line in mat + [[mat[r][c] for r in range(size)] for c in range(size)]:
            for i in range(size - 10):
                sl = line[i : i + 11]
                if sl == p1 or sl == p2:
                    score += 40
        # Rule 4: dark ratio balance
        dark = sum(sum(row) for row in mat)
        pct = dark * 100 / (size * size)
        score += int(abs(pct - 50) // 5) * 10
        return score

    best_score = 10**9
    best_mat = None
    best_mask = -1
    for m, fn in enumerate(mask_fns):
        mat = [row[:] for row in grid]
        for r in range(size):
            for c in range(size):
                if not func[r][c] and fn(r, c):
                    mat[r][c] ^= 1
        write_format(mat, m)
        sc = penalty(mat)
        if sc < best_score:
            best_score = sc
            best_mat = mat
            best_mask = m

    return best_mat, best_mask, func


def verify_decode_v3_m(mat, func):
    """Independent round-trip decoder verifying format bits, unmasking, RS syndromes, and URL."""
    size = len(mat)
    assert size == 29

    # Read both format info copies and confirm identical valid BCH(15, 5).
    tl_coords = [
        (8, 0), (8, 1), (8, 2), (8, 3), (8, 4), (8, 5), (8, 7), (8, 8),
        (7, 8), (5, 8), (4, 8), (3, 8), (2, 8), (1, 8), (0, 8),
    ]
    tr_bl_coords = [
        (size - 1, 8), (size - 2, 8), (size - 3, 8), (size - 4, 8),
        (size - 5, 8), (size - 6, 8), (size - 7, 8),
        (8, size - 8), (8, size - 7), (8, size - 6), (8, size - 5),
        (8, size - 4), (8, size - 3), (8, size - 2), (8, size - 1),
    ]
    fmt1 = 0
    fmt2 = 0
    for r, c in tl_coords:
        fmt1 = (fmt1 << 1) | mat[r][c]
    for r, c in tr_bl_coords:
        fmt2 = (fmt2 << 1) | mat[r][c]
    assert fmt1 == fmt2, f"Format copies differ: {hex(fmt1)} vs {hex(fmt2)}"

    unmasked_fmt = fmt1 ^ 0x5412
    ec_bits = (unmasked_fmt >> 13) & 3
    mask = (unmasked_fmt >> 10) & 7
    assert encode_format_bits(ec_bits, mask) == fmt1
    assert ec_bits == 0b00

    mask_fns = [
        lambda r, c: (r + c) % 2 == 0,
        lambda r, c: r % 2 == 0,
        lambda r, c: c % 3 == 0,
        lambda r, c: (r + c) % 3 == 0,
        lambda r, c: ((r // 2) + (c // 3)) % 2 == 0,
        lambda r, c: ((r * c) % 2) + ((r * c) % 3) == 0,
        lambda r, c: (((r * c) % 2) + ((r * c) % 3)) % 2 == 0,
        lambda r, c: (((r + c) % 2) + ((r * c) % 3)) % 2 == 0,
    ]
    fn = mask_fns[mask]

    bits = []
    col = size - 1
    up = True
    while col > 0:
        if col == 6:
            col -= 1
        rows = range(size - 1, -1, -1) if up else range(size)
        for r in rows:
            for dc in (0, -1):
                c = col + dc
                if not func[r][c]:
                    bits.append(mat[r][c] ^ (1 if fn(r, c) else 0))
        col -= 2
        up = not up

    cws = []
    for i in range(0, 70 * 8, 8):
        v = 0
        for b in bits[i : i + 8]:
            v = (v << 1) | b
        cws.append(v)

    assert rs_verify_syndromes(cws, 26), "Decoded RS syndromes non-zero!"

    mode = (cws[0] >> 4) & 0xF
    assert mode == 0b0100
    length = ((cws[0] & 0xF) << 4) | ((cws[1] >> 4) & 0xF)
    out = bytearray()
    for i in range(length):
        out.append(((cws[1 + i] & 0xF) << 4) | ((cws[2 + i] >> 4) & 0xF))
    return out.decode("ascii"), mask


def main():
    mat, mask, func = build_qr_v3_m(URL.encode("ascii"))
    decoded, dec_mask = verify_decode_v3_m(mat, func)
    assert decoded == URL and dec_mask == mask, f"Mismatch: {decoded!r}"

    size = len(mat)
    row_bytes = (size + 7) // 8
    packed = []
    for r in range(size):
        row = [0] * row_bytes
        for c in range(size):
            if mat[r][c]:
                row[c >> 3] |= 0x80 >> (c & 7)
        packed.extend(row)

    lines = [
        "#pragma once",
        "",
        "#include <cstdint>",
        "",
        "namespace eenk_dsn {",
        "",
        f"// ISO/IEC 18004 Version 3-M (29x29, 15% EC, mask {mask}) QR code for:",
        f"//   {URL}",
        "// Generated & round-trip verified by tools/gen_qr.py.",
        "// 1-bit row-major MSB-first (DSN_BITMAP_BW: set bit = black module).",
        f"static constexpr int kEenkQrSize = {size};",
        f"static constexpr uint8_t kEenkQrBitmap[{len(packed)}] = {{",
    ]
    for r in range(size):
        chunk = packed[r * row_bytes : (r + 1) * row_bytes]
        lines.append("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ",")
    lines += [
        "};",
        "",
        "}  // namespace eenk_dsn",
        "",
    ]

    with open(OUT_HEADER, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print(f"Verified & wrote {OUT_HEADER} ({size}x{size}, {len(packed)} bytes, mask={mask}, url={decoded})")


if __name__ == "__main__":
    main()
