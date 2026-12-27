#!/usr/bin/env python3
"""Copy a program and let its SizeOfImage end with the data of its last section, inside a page, as some programs' headers do.

usage: partial_page_image.py INPUT OUTPUT
"""

import struct
import sys
from pathlib import Path

data = bytearray(Path(sys.argv[1]).read_bytes())
pe = struct.unpack_from("<I", data, 0x3c)[0]
count, optional_size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
optional = pe + 24
sections = [struct.unpack_from("<II", data, optional + optional_size + index * 40 + 8) for index in range(count)]
size = max((address + virtual_size + 0x1ff) & ~0x1ff for virtual_size, address in sections)
if size % 0x1000 == 0:
    sys.exit("the last section ends with its page")
struct.pack_into("<I", data, optional + 56, size)
Path(sys.argv[2]).write_bytes(data)
