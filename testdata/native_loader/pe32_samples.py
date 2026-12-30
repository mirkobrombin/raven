"""Small 32-bit images with one of everything a PA19 patch moves, filled at random from a seed, and rifts to move them by."""

import random
import struct

import pe32_rifts

SECTIONS = [(b".text", 0x1000, 0x1C00, 0x60000020), (b".orpc", 0x3000, 0x400, 0x60000020), (b".rdata", 0x4000, 0x800, 0x40000040),
            (b".rsrc", 0x5000, 0x200, 0x40000040), (b".reloc", 0x6000, 0x600, 0x42000040)]
CODE = [(0x1000, 0x1C00), (0x3000, 0x400)]


class Sample:
    def __init__(self, seed, base):
        self.random = random.Random(seed)
        self.base = base
        self.memory = bytearray(0x7000)
        self.fill_code()
        self.fill_tables()
        self.fill_resources()
        self.fill_relocations()

    def put(self, rva, *values):
        struct.pack_into(f"<{len(values)}I", self.memory, rva, *(value & 0xFFFFFFFF for value in values))

    def code_address(self):
        start, size = self.random.choice(CODE)
        return start + self.random.randrange(size)

    def fill_code(self):
        """Random bytes under branches, near and far, some of which overlap the relocated addresses or lead into them."""
        for start, size in CODE:
            self.memory[start:start + size] = self.random.randbytes(size)
            for _ in range(size // 12):
                at = start + self.random.randrange(size - 8)
                opcode = self.random.choice((b"\xe8", b"\xe9", b"\x0f" + bytes([0x80 + self.random.randrange(16)])))
                target = self.code_address() if self.random.randrange(3) else at + self.random.randrange(-160, 160)
                self.memory[at:at + len(opcode)] = opcode
                self.put(at + len(opcode), target - at - len(opcode) - 4)
        self.sites = [start + 8 * index + self.random.randrange(5) for start, size in CODE for index in range(size // 8 - 1)
                      if not self.random.randrange(4)]
        self.sites += range(0x4600, 0x4700, 4)
        for site in self.sites:
            self.put(site, self.base + self.random.randrange(0x7400))

    def fill_tables(self):
        """Two imported libraries, the second without a table of names, and five exports."""
        names = 0x4400
        for index, (lookup, thunks) in enumerate(((0x4100, 0x4140), (0, 0x4180))):
            self.put(0x4000 + 20 * index, lookup, 0, 0, names + 0x80 + 16 * index, thunks)
            for table in {lookup, thunks} - {0}:
                self.put(table, names, 0x80000007, names + 16, names + 32 * (index + 1), 0)
        self.put(0x4200 + 12, 0x4470, 1, 5, 4, 0x4240, 0x4260, 0x4280)
        self.put(0x4240, self.code_address(), 0, self.code_address(), self.code_address(), 0x4600)
        self.put(0x4260, 0x4440, 0x4448, 0x4450, 0x4458)

    def fill_resources(self):
        """A type by name and one by number, down to one entry each through a directory of its own."""
        def directory(offset, named, *entries):
            struct.pack_into("<HH", self.memory, 0x5000 + offset + 12, named, len(entries) // 2 - named)
            self.put(0x5000 + offset + 16, *entries)
        directory(0, 1, 0x80000100, 0x80000020, 3, 0x80000038)
        directory(0x20, 0, 1, 0xC0)
        directory(0x38, 0, 1, 0x80000050)
        directory(0x50, 0, 0x409, 0xD0)
        self.put(0x50C0, 0x5140, 0x20, 0, 0)
        self.put(0x50D0, 0x5170, 0x30, 0, 0)

    def fill_relocations(self):
        """The table in address order, but for one page that has its entries backwards and one of them twice."""
        pages = {}
        for site in self.sites:
            pages.setdefault(site & ~0xFFF, []).append(0x3000 | site & 0xFFF)
        pages[0x1000] = pages[0x1000][::-1] + pages[0x1000][:1]
        table = b""
        for page, entries in pages.items():
            entries += [0] * (len(entries) & 1)
            table += struct.pack(f"<II{len(entries)}H", page, 8 + 2 * len(entries), *entries)
        self.memory[0x6000:0x6000 + len(table)] = table
        self.table_size = len(table)

    def file(self, stamp):
        """The image as a file, with an odd byte after its sections."""
        out = bytearray(0x400)
        out[:2] = b"MZ"
        struct.pack_into("<I", out, 60, 0x80)
        struct.pack_into("<4sHHIIIHH", out, 0x80, b"PE\0\0", 0x14C, len(SECTIONS), stamp, 0, 0, 224, 0x2102)
        struct.pack_into("<HBBIIIIIIIII", out, 0x98, 0x10B, 10, 0, 0x2000, 0x1000, 0, 0x1000, 0x1000, 0x4000, self.base, 0x1000, 0x200)
        struct.pack_into("<II", out, 0x98 + 56, 0x7000, 0x400)
        struct.pack_into("<I", out, 0x98 + 92, 16)
        for index, place in ((0, (0x4200, 0x100)), (1, (0x4000, 60)), (2, (0x5000, 0x200)), (5, (0x6000, self.table_size))):
            struct.pack_into("<II", out, 0x98 + 96 + 8 * index, *place)
        for index, (name, start, size, flags) in enumerate(SECTIONS):
            # A little less than on disk, so that branches end where the section does and not its last sector.
            struct.pack_into("<8s6IHHI", out, 0x178 + 40 * index, name, size - 24, start, size, len(out), 0, 0, 0, 0, flags)
            out += self.memory[start:start + size]
        return bytes(out) + b"!"

    def rifts(self):
        """Every table moves by some amount, and the code by a different one every few hundred bytes."""
        starts = sorted(self.random.sample(range(0x1000, 0x5800), 24))
        return [(start, start + self.random.choice((-0xC00, -48, -5, 0, 3, 16, 130, 0x2340))) for start in starts]


def sample(seed, old_base, new_base, stamp, with_checksum):
    """An old file, what it is compared as, the rifts and what the patch refers back to."""
    source = Sample(seed, old_base)
    old, rifts = source.file(0x4F000000 + seed), source.rifts()
    compared = pe32_rifts.normalized(old, new_base, stamp, with_checksum)
    return old, compared, rifts, pe32_rifts.rewritten(compared, rifts)
