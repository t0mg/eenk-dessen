#!/usr/bin/env python3
"""Generate a minimal, MIT-licensed French Z-machine v5 test fixture (french_demo.z5).

Exercises:
  - Z-machine v5 header, header extension table, and a custom Unicode translation
    table (non-default ordering for French accented characters: î, é, è, ê, à, …)
  - Dictionary-probed French language auto-detection (lang=fr) & French palettes
  - UTF-8 -> custom ZSCII accented command parsing (`examiner boîte` -> `ordinateur`)
  - French prose elisions (`l'atelier`, `d'une fenêtre`, `l'intérieur`)
  - Per-turn Quetzal 1.4 save persistence
"""

from __future__ import annotations

import struct
import sys
from pathlib import Path

A0 = "abcdefghijklmnopqrstuvwxyz"
A1 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
A2 = " \n0123456789.,!?_#'\"/\\-:()"

# Custom Z-machine v5 Unicode translation table (ZSCII 155..155+N-1).
# Intentionally ordered differently from the default Z-machine Unicode table
# so tests prove the VM reads and uses the story's custom table.
CUSTOM_UNICODE = [
    0x00EE,  # 155: î
    0x00E9,  # 156: é
    0x00E8,  # 157: è
    0x00EA,  # 158: ê
    0x00E0,  # 159: à
    0x00E2,  # 160: â
    0x00E7,  # 161: ç
    0x00F4,  # 162: ô
    0x00F9,  # 163: ù
    0x00FB,  # 164: û
    0x00AB,  # 165: «
    0x00BB,  # 166: »
    0x0153,  # 167: œ
    0x00C9,  # 168: É
    0x00C0,  # 169: À
]
UNICODE_TO_ZSCII = {cp: 155 + i for i, cp in enumerate(CUSTOM_UNICODE)}

# French dictionary words (probed by EenkZLexicon for lang=fr + palettes + scene nouns).
DICT_WORDS = [
    "allumer",
    "atelier",
    "attendre",
    "avec",
    "bas",
    "bois",
    "boîte",
    "bureau",
    "clé",
    "dans",
    "descendre",
    "encore",
    "entrer",
    "est",
    "examiner",
    "fenêtre",
    "fermer",
    "haut",
    "inventaire",
    "lampe",
    "lire",
    "mettre",
    "monter",
    "non",
    "nord",
    "ordinateur",
    "ouest",
    "oui",
    "ouvrir",
    "poser",
    "pousser",
    "prendre",
    "regarder",
    "sortir",
    "sud",
    "sur",
    "table",
    "éteindre",
]


def str_to_zscii(text: str) -> list[int]:
    out: list[int] = []
    for ch in text:
        if ch == "\n":
            out.append(13)
        else:
            cp = ord(ch)
            if 32 <= cp <= 126:
                out.append(cp)
            elif cp in UNICODE_TO_ZSCII:
                out.append(UNICODE_TO_ZSCII[cp])
            else:
                raise ValueError(f"Character {ch!r} (U+{cp:04X}) missing from CUSTOM_UNICODE")
    return out


def zscii_to_zchars(zscii: list[int]) -> list[int]:
    zchars: list[int] = []
    for c in zscii:
        if c == 32:
            zchars.append(0)
        elif c == 13:
            zchars.extend([5, 7])  # A2 newline
        elif 32 <= c <= 126 and chr(c) in A0:
            zchars.append(A0.index(chr(c)) + 6)
        elif 32 <= c <= 126 and chr(c) in A1:
            zchars.extend([4, A1.index(chr(c)) + 6])
        elif 32 <= c <= 126 and chr(c) in A2[2:]:
            zchars.extend([5, A2.index(chr(c)) + 6])
        else:
            # 10-bit ZSCII escape: shift to A2, 6, hi5, lo5
            zchars.extend([5, 6, (c >> 5) & 0x1F, c & 0x1F])
    return zchars


def pack_zstring(text: str) -> bytes:
    zchars = zscii_to_zchars(str_to_zscii(text))
    if not zchars:
        zchars = [5, 5, 5]
    while len(zchars) % 3 != 0:
        zchars.append(5)
    words = bytearray()
    for i in range(0, len(zchars), 3):
        w = (zchars[i] << 10) | (zchars[i + 1] << 5) | zchars[i + 2]
        if i + 3 >= len(zchars):
            w |= 0x8000
        words += struct.pack(">H", w)
    return bytes(words)


def encode_dict_word_v5(word: str) -> bytes:
    # v5 dictionary keys are 9 Z-characters packed into 3 big-endian words (6 bytes).
    zchars = zscii_to_zchars(str_to_zscii(word.lower()))[:9]
    while len(zchars) < 9:
        zchars.append(5)
    out = bytearray()
    for w_idx in range(3):
        w = (zchars[w_idx * 3] << 10) | (zchars[w_idx * 3 + 1] << 5) | zchars[w_idx * 3 + 2]
        if w_idx == 2:
            w |= 0x8000
        out += struct.pack(">H", w)
    return bytes(out)


class Assembler:
    """Minimal Z-machine v5 bytecode emitter with forward/backward label patching."""

    def __init__(self, base_addr: int) -> None:
        self.base = base_addr
        self.buf = bytearray()
        self.labels: dict[str, int] = {}
        self.fixups: list[tuple[str, int, str, bool]] = []

    def pc(self) -> int:
        return self.base + len(self.buf)

    def label(self, name: str) -> None:
        self.labels[name] = self.pc()

    def emit(self, data: bytes) -> None:
        self.buf += data

    def split_window(self, lines: int) -> None:
        # VAR 0x0A -> 0xEA, types: small_const (01) + omitted (11 11 11) = 0x7F
        self.emit(bytes([0xEA, 0x7F, lines]))

    def set_window(self, win: int) -> None:
        # VAR 0x0B -> 0xEB
        self.emit(bytes([0xEB, 0x7F, win]))

    def set_cursor(self, line: int, col: int) -> None:
        # VAR 0x0F -> 0xEF, types: small_const, small_const = 0x5F
        self.emit(bytes([0xEF, 0x5F, line, col]))

    def print_text(self, text: str) -> None:
        # 0OP print (0xB2) + inline Z-string
        self.emit(bytes([0xB2]) + pack_zstring(text))

    def new_line(self) -> None:
        self.emit(bytes([0xBB]))

    def storeb(self, array_addr: int, idx: int, val: int) -> None:
        # VAR 0x02 -> 0xE2, types: large_const(00), small_const(01), small_const(01), omitted(11) = 0x17
        self.emit(struct.pack(">BBHBB", 0xE2, 0x17, array_addr, idx, val))

    def aread(self, text_buf: int, parse_buf: int, store_var: int) -> None:
        # VAR 0x04 -> 0xE4, types: large_const(00), large_const(00), omitted(11), omitted(11) = 0x0F
        self.emit(struct.pack(">BBHHB", 0xE4, 0x0F, text_buf, parse_buf, store_var))

    def loadw(self, array_addr: int, word_idx: int, store_var: int) -> None:
        # 2OP 0x0F in VAR form -> 0xCF, types: large_const(00), small_const(01) = 0x1F
        self.emit(struct.pack(">BBHBB", 0xCF, 0x1F, array_addr, word_idx, store_var))

    def je_var_const(self, var_num: int, const_val: int, target_label: str, branch_if_eq: bool) -> None:
        # 2OP 0x01 in VAR form -> 0xC1, types: var(10), large_const(00) = 0x8F
        self.emit(struct.pack(">BBBH", 0xC1, 0x8F, var_num, const_val))
        pos = len(self.buf)
        self.emit(b"\x00\x00")
        self.fixups.append(("branch", pos, target_label, branch_if_eq))

    def jump(self, target_label: str) -> None:
        # 1OP 0x0C with large_const (00) -> 0x8C
        self.emit(bytes([0x8C]))
        pos = len(self.buf)
        self.emit(b"\x00\x00")
        self.fixups.append(("jump", pos, target_label, True))

    def finalize(self) -> bytes:
        for kind, pos, target_label, branch_on_true in self.fixups:
            target = self.labels[target_label]
            pc_after = self.base + pos + 2
            offset = target - pc_after + 2
            if kind == "branch":
                assert -8192 <= offset <= 8191, f"branch offset out of range: {offset}"
                u14 = offset & 0x3FFF
                hi = ((0x80 if branch_on_true else 0x00) | ((u14 >> 8) & 0x3F))
                lo = u14 & 0xFF
                self.buf[pos] = hi
                self.buf[pos + 1] = lo
            elif kind == "jump":
                self.buf[pos : pos + 2] = struct.pack(">h", offset)
        return bytes(self.buf)


def build_french_z5() -> bytes:
    # Dynamic RAM layout (0x0000..0x03FF, 1024 bytes)
    obj_table_addr = 0x0040   # 192 bytes zeroed (v5 default props)
    globals_addr = 0x0100     # 480 bytes (240 globals)
    text_buf_addr = 0x02E0    # 128 bytes (maxLen=120 at +0, len at +1, chars at +2..)
    parse_buf_addr = 0x0360   # 96 bytes (maxTokens=16 at +0, count at +1, tokens at +2..)
    ext_table_addr = 0x03C0   # Header extension table (8 bytes: count=3, 0, 0, unicode_addr)
    unicode_addr = 0x03C8     # Custom Unicode table (1 + 2*N bytes)
    dynamic_size = 0x0400

    dyn = bytearray(dynamic_size)
    dyn[text_buf_addr] = 120
    dyn[parse_buf_addr] = 16

    # Header extension table: 3 words, word 3 = custom Unicode table address
    struct.pack_into(">HHHH", dyn, ext_table_addr, 3, 0, 0, unicode_addr)
    dyn[unicode_addr] = len(CUSTOM_UNICODE)
    for i, cp in enumerate(CUSTOM_UNICODE):
        struct.pack_into(">H", dyn, unicode_addr + 1 + i * 2, cp)

    # Static memory starts at 0x0400 with the sorted v5 dictionary.
    dict_addr = dynamic_size
    separators = b".,\"'"
    entry_len = 7  # 6 key bytes + 1 metadata byte
    encoded_pairs = sorted((encode_dict_word_v5(w), w) for w in sorted(set(DICT_WORDS)))

    dict_bytes = bytearray()
    dict_bytes.append(len(separators))
    dict_bytes += separators
    dict_bytes.append(entry_len)
    dict_bytes += struct.pack(">h", len(encoded_pairs))

    dict_word_addrs: dict[str, int] = {}
    entries_start = dict_addr + len(dict_bytes)
    for idx, (key, word) in enumerate(encoded_pairs):
        dict_word_addrs[word] = entries_start + idx * entry_len
        dict_bytes += key + b"\x00"

    # Pad to 4-byte boundary for clean high memory / initial PC alignment.
    static_pad = bytearray(dict_bytes)
    while (dynamic_size + len(static_pad)) % 4 != 0:
        static_pad.append(0)

    code_addr = dynamic_size + len(static_pad)
    asm = Assembler(code_addr)

    room_desc = (
        "L'atelier\n"
        "Vous êtes dans un petit atelier silencieux. "
        "Sur le bureau repose une boîte en bois près d'une fenêtre entrouverte."
    )
    box_desc = (
        "Vous examinez la boîte : à l'intérieur se trouve "
        "un vieil ordinateur portable et une clé en laiton."
    )

    # Globals: 0x10 = scratch (aread return key), 0x11 = token0, 0x12 = token1
    g_tmp = 0x10
    g_tok0 = 0x11
    g_tok1 = 0x12

    # Draw v5 status bar line in upper window (shown in top bar of ZStoryPlayer)
    asm.split_window(1)
    asm.set_window(1)
    asm.set_cursor(1, 1)
    asm.print_text(" L'atelier")
    asm.set_window(0)

    # Opening prose
    asm.print_text(room_desc)
    asm.new_line()

    # Main command loop
    asm.label("loop")
    asm.new_line()
    asm.print_text("> ")
    asm.storeb(text_buf_addr, 1, 0)
    asm.storeb(parse_buf_addr, 1, 0)
    asm.aread(text_buf_addr, parse_buf_addr, g_tmp)

    # parse_buf + 2 (word index 1) = token 0 dict addr; parse_buf + 6 (word index 3) = token 1 dict addr
    asm.loadw(parse_buf_addr, 1, g_tok0)
    asm.loadw(parse_buf_addr, 3, g_tok1)

    # Check `examiner boîte`
    asm.je_var_const(g_tok0, dict_word_addrs["examiner"], "check_look", branch_if_eq=False)
    asm.je_var_const(g_tok1, dict_word_addrs["boîte"], "unknown", branch_if_eq=False)
    asm.print_text(box_desc)
    asm.new_line()
    asm.jump("loop")

    # Check `regarder`
    asm.label("check_look")
    asm.je_var_const(g_tok0, dict_word_addrs["regarder"], "unknown", branch_if_eq=False)
    asm.print_text(room_desc)
    asm.new_line()
    asm.jump("loop")

    # Fallback response
    asm.label("unknown")
    asm.print_text("Rien ne se passe.")
    asm.new_line()
    asm.jump("loop")

    code_bytes = asm.finalize()

    story = bytearray(dyn + static_pad + code_bytes)
    # Pad total length to a multiple of 4 (v5 file length scale factor = 4).
    while len(story) % 4 != 0:
        story.append(0)

    # Compute standard Z-machine checksum (sum of bytes from 0x40 to EOF mod 65536).
    checksum = sum(story[0x40:]) & 0xFFFF

    # Populate 64-byte v5 header.
    story[0x00] = 5  # Z-machine version 5
    struct.pack_into(">H", story, 0x02, 1)                # release 1
    struct.pack_into(">H", story, 0x04, code_addr)        # high memory base
    struct.pack_into(">H", story, 0x06, code_addr)        # initial PC
    struct.pack_into(">H", story, 0x08, dict_addr)        # dictionary address
    struct.pack_into(">H", story, 0x0A, obj_table_addr)   # object table address
    struct.pack_into(">H", story, 0x0C, globals_addr)     # globals table address
    struct.pack_into(">H", story, 0x0E, dynamic_size)     # static memory base
    story[0x12:0x18] = b"261230"                          # serial number
    struct.pack_into(">H", story, 0x18, 0)                # abbreviations table (none)
    struct.pack_into(">H", story, 0x1A, len(story) // 4)  # file length / 4
    struct.pack_into(">H", story, 0x1C, checksum)         # checksum
    struct.pack_into(">H", story, 0x34, 0)                # standard alphabet table
    struct.pack_into(">H", story, 0x36, ext_table_addr)   # header extension table

    return bytes(story)


def main() -> None:
    out_path = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent / "french_demo.z5"
    data = build_french_z5()
    out_path.write_bytes(data)
    print(f"Wrote {out_path} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
