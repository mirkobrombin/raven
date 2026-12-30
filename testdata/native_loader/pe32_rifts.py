"""How the maker of a PA19 patch rewrites an old 32-bit executable before it compares it with the new one.

First normalized() gives the image the new file's base address and time stamp. Then rewritten() moves its addresses to where the new file
has them: the patch lists rifts, pairs of an old RVA and the new RVA that things from there on moved to. The same rules are written in C
in native/guest/raven-mspatcha/image32.c; the fixtures use these to make patches that only a right decoder can apply.
"""

import bisect
import struct
from array import array

EXECUTABLE = 0x20000000
HIGHLOW = 3


class Image:
    def __init__(self, data):
        self.data = bytes(data)
        header = self.u32(60)
        self.count = struct.unpack_from("<H", data, header + 6)[0]
        self.stamp, self.optional = header + 8, header + 24
        table = self.optional + struct.unpack_from("<H", data, header + 20)[0]
        self.base, self.top = self.u32(self.optional + 28), self.u32(self.optional + 56)
        # Virtual size, RVA, raw size, raw offset and flags of each section.
        self.sections = [struct.unpack_from("<4I", data, table + 40 * index + 8) + (self.u32(table + 40 * index + 36),)
                         for index in range(self.count)]

    def u32(self, offset):
        return struct.unpack_from("<I", self.data, offset)[0]

    def directory(self, index):
        return struct.unpack_from("<II", self.data, self.optional + 96 + 8 * index)

    def offset(self, rva):
        for _, start, raw_size, raw, _ in self.sections:
            if start <= rva < start + raw_size:
                return raw + rva - start
        return rva

    def relocations(self):
        """The RVAs of the 32-bit addresses the relocation table lists, in its order."""
        rva, size = self.directory(5)
        at = self.offset(rva)
        end = at + size
        while size and at + 8 <= end:
            page, block = struct.unpack_from("<II", self.data, at)
            if block < 8:
                return
            for entry in struct.unpack_from(f"<{(block - 8) // 2}H", self.data, at + 8):
                if entry >> 12 == HIGHLOW:
                    yield page + (entry & 0xFFF)
            at += block


def put(data, offset, value):
    struct.pack_into("<I", data, offset, value & 0xFFFFFFFF)


def checksum(data, field):
    """The image checksum of the PE header, whose own field counts as zero."""
    padded = bytearray(data) + bytes(len(data) & 1)
    put(padded, field, 0)
    total = sum(array("H", bytes(padded)))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return total + len(data)


def normalized(data, base, stamp, with_checksum=True):
    image, out = Image(data), bytearray(data)
    if base != image.base:
        for rva in image.relocations():
            at = image.offset(rva)
            put(out, at, image.u32(at) + base - image.base)
    put(out, image.optional + 28, base)
    put(out, image.stamp, stamp)
    put(out, image.optional + 64, checksum(out, image.optional + 64) if with_checksum else 0)
    return bytes(out)


def mover(rifts):
    starts = [old for old, _ in rifts]

    def move(rva):
        index = bisect.bisect_right(starts, rva) - 1
        return rva + rifts[index][1] - rifts[index][0] if index >= 0 else rva
    return move


def move_imports(image, out, move):
    at = image.offset(image.directory(1)[0])
    while image.directory(1)[1] and image.u32(at + 12):
        for table in {image.u32(at), image.u32(at + 16)} - {0}:
            entry = image.offset(table)
            while image.u32(entry):
                if not image.u32(entry) >> 31:
                    put(out, entry, move(image.u32(entry)))
                entry += 4
        for field in (0, 12, 16):
            if image.u32(at + field):
                put(out, at + field, move(image.u32(at + field)))
        at += 20


def move_exports(image, out, move):
    rva, size = image.directory(0)
    if not size:
        return
    at = image.offset(rva)
    functions, names = image.u32(at + 20), image.u32(at + 24)
    tables = [(image.offset(image.u32(at + 28)), functions), (image.offset(image.u32(at + 32)), names)]
    for entry in [at + field for field in (12, 28, 32, 36)] + [start + 4 * index for start, count in tables for index in range(count)]:
        if image.u32(entry):
            put(out, entry, move(image.u32(entry)))


def move_resources(image, out, move):
    """Offsets in the tree count from the start of the resources, which moves too."""
    root, size = image.directory(2)
    if not size:
        return
    start = image.offset(root)

    def shifted(value):
        offset = value & 0x7FFFFFFF
        return value & 0x80000000 | (move(root + offset) - move(root)) & 0x7FFFFFFF

    def walk(directory):
        named, numbered = struct.unpack_from("<HH", image.data, directory + 12)
        for entry in range(directory + 16, directory + 16 + 8 * (named + numbered), 8):
            name, target = image.u32(entry), image.u32(entry + 4)
            if name >> 31:
                put(out, entry, shifted(name))
            put(out, entry + 4, shifted(target))
            if target >> 31:
                walk(start + (target & 0x7FFFFFFF))
            else:
                put(out, start + target, move(image.u32(start + target)))
    walk(start)


def move_branches(image, out, move):
    """Calls and long jumps between executable sections, found byte by byte. Those over or into a relocated address are not code."""
    code = [section for section in image.sections if section[4] & EXECUTABLE]
    relocated = {rva + index for rva in image.relocations() for index in range(4)}
    for size, start, raw_size, raw, _ in code:
        at, end = raw, raw + min(size, raw_size) - 4
        while at < end:
            first, second = image.data[at], image.data[at + 1]
            opcode = 1 if first in (0xE8, 0xE9) else 2 if first == 0x0F and second & 0xF0 == 0x80 and at + 1 < end else 0
            if opcode:
                old = struct.unpack_from("<i", image.data, at + opcode)[0]
                operand = start + at - raw + opcode
                target = operand + 4 + old
                if any(rva <= target < rva + length for length, rva, _, _, _ in code) and target not in relocated and \
                        relocated.isdisjoint(range(operand, operand + 4)):
                    new = move(target) - move(operand + 4)
                    # A jump that fits one byte before or after was not made of these four.
                    if first == 0xE8 or not (-128 <= old < 128 or -128 <= new < 128):
                        put(out, at + opcode, new)
                    at += opcode + 4
                    continue
            at += 1


def move_relocations(image, out, move):
    """The table is written again in the order of the new addresses, over what follows it in its section when it grew."""
    rva, size = image.directory(5)
    if not size:
        return
    pages, table = {}, b""
    for site in sorted(move(site) for site in image.relocations()):
        pages.setdefault(site & ~0xFFF, []).append(HIGHLOW << 12 | site & 0xFFF)
    for page, entries in pages.items():
        entries += [0] * (len(entries) & 1)
        table += struct.pack(f"<II{len(entries)}H", page, 8 + 2 * len(entries), *entries)
    at = image.offset(rva)
    room = next(raw + raw_size for _, start, raw_size, raw, _ in image.sections if start <= rva < start + raw_size) - at
    table = table.ljust(size, b"\0")[:room]
    out[at:at + len(table)] = table


def rewritten(data, rifts):
    if not rifts:
        return bytes(data)
    image, out, move = Image(data), bytearray(data), mover(rifts)
    for rva in image.relocations():
        at = image.offset(rva)
        value = image.u32(at) - image.base
        if 0 <= value < image.top:
            put(out, at, move(value) + image.base)
    move_imports(image, out, move)
    move_exports(image, out, move)
    move_resources(image, out, move)
    move_branches(image, out, move)
    move_relocations(image, out, move)
    return bytes(out)
