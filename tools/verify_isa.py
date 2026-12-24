#!/usr/bin/env python3
"""Verify every instruction in a linked ELF's .text section is valid RV32IM
for the dessen VM (DVM_RVC=0: 32-bit instructions only, no C/F/D/A/CSR)."""

import re
import subprocess
import sys

ALLOWED_OPS = {
    # RV32I
    "lui", "auipc", "jal", "jalr",
    "beq", "bne", "blt", "bge", "bltu", "bgeu",
    "lb", "lh", "lw", "lbu", "lhu", "sb", "sh", "sw",
    "addi", "slti", "sltiu", "xori", "ori", "andi", "slli", "srli", "srai",
    "add", "sub", "sll", "slt", "sltu", "xor", "srl", "sra", "or", "and",
    # RV32M
    "mul", "mulh", "mulhsu", "mulhu", "div", "divu", "rem", "remu",
    # System / memory ordering supported by dessen VM (+ ebreak trap emitted by
    # precompiled libc_nano on unreachable UB paths; cleanly faults if ever hit)
    "ecall", "fence", "ebreak",
}


def main() -> int:
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} <objdump> <elf>", file=sys.stderr)
        return 2
    objdump, elf = sys.argv[1], sys.argv[2]
    proc = subprocess.run(
        [objdump, "-d", "-M", "no-aliases", elf],
        check=True,
        stdout=subprocess.PIPE,
        text=True,
    )
    bad = []
    total = 0
    for line in proc.stdout.splitlines():
        m = re.match(r"^\s*([0-9a-f]+):\s+([0-9a-f]+)\s+(\S+)", line)
        if not m:
            continue
        addr, word, op = m.groups()
        # Skip the 16-byte DSN1 binary header at 0x0..0xf
        if int(addr, 16) < 16:
            continue
        total += 1
        if len(word) != 8 or op not in ALLOWED_OPS:
            bad.append(line.strip())

    print(f"Checked {total} instructions in {elf}")
    if bad:
        print(f"ERROR: Found {len(bad)} unsupported/non-RV32IM instructions:")
        for b in bad[:25]:
            print(" ", b)
        return 1
    print("OK: 100% pure RV32IM (DVM_RVC=0 compatible)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
