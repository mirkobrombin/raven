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
