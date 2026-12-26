"""Writes a binary image as the numbers a C++ array initializer includes, padded to whole instructions.

usage: guest_core.py IMAGE OUTPUT
"""

import sys
from pathlib import Path

image = Path(sys.argv[1]).read_bytes()
image += bytes(-len(image) % 4)
Path(sys.argv[2]).write_text("".join(",".join(map(str, image[at:at + 32])) + ",\n" for at in range(0, len(image), 32)))
