"""Writes compiled help files (.chm) for the tests: a directory of names, a plain section and one compressed with LZX.

Usage: help_fixtures.py OUTPUT.chm [FOLDER]
Every file below FOLDER goes in compressed; without a folder it is the book of the tests. Files whose names begin with # or $ are the
compiler's own and stay plain.
"""
import struct
import sys
from pathlib import Path

FRAME = 0x8000
RESET = 2
SLOTS = 32
CHUNK = 0x1000


class Bits:
    """Sixteen bits at a time, the highest first."""

    def __init__(self):
        self.out = bytearray()
        self.value = 0
        self.count = 0

    def put(self, value, count):
        for shift in range(count - 1, -1, -1):
            self.value = self.value << 1 | (value >> shift & 1)
            self.count += 1
            if self.count == 16:
                self.out += struct.pack("<H", self.value)
                self.value = self.count = 0

    def align(self):
        if self.count:
            self.put(0, 16 - self.count)


def slot_table():
    slots, base = [], 0
    for slot in range(SLOTS):
        extra = 0 if slot < 4 else (slot - 2) // 2
        slots.append((base, extra))
        base += 1 << extra
    return slots


def put_lengths(bits, previous, wanted):
    """The lengths of a code as steps from the previous ones, each step a code of its own with one bit."""
    steps = [(old - new) % 17 for old, new in zip(previous, wanted)]
    kinds = sorted(set(steps))
    kinds += [kind for kind in range(17) if kind not in kinds][:2 - len(kinds)]
    assert len(kinds) == 2
    kinds.sort()
    for kind in range(20):
        bits.put(1 if kind in kinds else 0, 4)
    for step in steps:
        bits.put(kinds.index(step), 1)

