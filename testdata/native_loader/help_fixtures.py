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


def compress(data):
    """Every other frame holds matches, those between them a block of plain bytes. Returns the stream and where its frames start."""
    slots = slot_table()
    bits, starts = Bits(), []
    lengths = [7] * 7 + [8] * 242
    for number in range(0, (len(data) + FRAME - 1) // FRAME):
        start = number * FRAME
        frame = data[start:start + FRAME]
        fresh = number % RESET == 0
        starts.append(len(bits.out))
        if fresh:
            bits.put(0, 1)
            main, tail, seen = [0] * 512, [0] * 249, {}
        if number % 4 == 3:
            bits.put(3, 3)
            bits.put(len(frame), 24)
            if bits.count:
                bits.align()
            else:
                bits.put(0, 16)
            bits.out += struct.pack("<3I", 1, 1, 1) + frame + b"\0" * (len(frame) & 1)
            continue
        bits.put(1, 3)
        bits.put(len(frame), 24)
        put_lengths(bits, main[:256], [9] * 256)
        put_lengths(bits, main[256:], [9] * 256)
        put_lengths(bits, tail, lengths)
        main, tail = [9] * 512, lengths
        at, end = start, start + len(frame)
        while at < end:
            key = data[at:at + 4]
            found = seen.get(key)
            seen[key] = at
            size = 0
            if found is not None and at - found < 0x10000 - 3:
                while size < 257 and at + size < end and data[found + size] == data[at + size]:
                    size += 1
            if size < 4:
                bits.put(data[at], 9)
                at += 1
                continue
            place = at - found + 2
            slot = max(index for index, (base, _) in enumerate(slots) if base <= place)
            bits.put(256 + slot * 8 + min(size - 2, 7), 9)
            if size >= 9:
                rest = size - 9
                bits.put(rest if rest < 7 else rest + 7, 7 if rest < 7 else 8)
            bits.put(place - slots[slot][0], slots[slot][1])
            at += size
        bits.align()
    return bytes(bits.out), starts


def number(value):
    out = [value & 0x7F]
    while value := value >> 7:
        out.append(value & 0x7F | 0x80)
    return bytes(reversed(out))


def directory(entries):
    chunks, lines, size = [], [], 0
    for name, section, offset, length in sorted(entries, key=lambda entry: entry[0].lower()):
        text = name.encode()
        line = number(len(text)) + text + number(section) + number(offset) + number(length)
        if size + len(line) > CHUNK - 0x14 - 2 - 2 * (len(lines) // 5 + 1):
            chunks.append(lines)
            lines, size = [], 0
        lines.append((text, line))
        size += len(line)
    chunks.append(lines)
    out = []
    for index, lines in enumerate(chunks):
        body = b"".join(line for _, line in lines)
        places, at = [], 0
        for count, (_, line) in enumerate(lines):
            if count and count % 5 == 0:
                places.append(at)
            at += len(line)
        free = CHUNK - 0x14 - len(body)
        quick = b"".join(struct.pack("<H", place) for place in reversed(places)) + struct.pack("<H", len(lines))
        head = struct.pack("<4sIIii", b"PMGL", free, 0, index - 1, index + 1 if index + 1 < len(chunks) else -1)
        out.append(head + body + b"\0" * (free - len(quick)) + quick)
    leaves, root = len(out), -1
    if leaves > 1:
        body = b"".join(number(len(lines[0][0])) + lines[0][0] + number(index) for index, lines in enumerate(chunks))
        free = CHUNK - 8 - len(body)
        root = leaves
        out.append(struct.pack("<4sI", b"PMGI", free) + body + b"\0" * (free - 2) + struct.pack("<H", leaves))
    store = bytes.fromhex("6A92025D2E21D0119DF900A0C922E6EC")
    head = struct.pack("<4s5I", b"ITSP", 1, 0x54, 0x0A, CHUNK, 2)
    head += struct.pack("<IiiiiII", 1 if root < 0 else 2, root, 0, leaves - 1, -1, len(out), 0x409)
    head += store + struct.pack("<Iiii", 0x54, -1, -1, -1)
    return head + b"".join(out)

