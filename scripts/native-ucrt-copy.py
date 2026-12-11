#!/usr/bin/env python3
"""Check that the C runtime stays Raven's when a copy of another program sits in the prefix's system directory as ucrtbase.dll.

The Visual C++ redistributable leaves Microsoft's ucrtbase.dll there, which has none of the functions Raven's answers beyond the
standard ones. The program imports one of them, strtoumax.

usage: native-ucrt-copy.py RAVEN CLIENT PREFIX SYSTEM_SUBFOLDER
"""

import os
from pathlib import Path
import subprocess
import sys


def main():
    raven, client, prefix, system = map(Path, sys.argv[1:])
    folder = prefix / "drive_c/windows" / system
    folder.mkdir(parents=True, exist_ok=True)
    # A well-formed program of the right width that exports nothing the client imports.
    (folder / "ucrtbase.dll").write_bytes(client.read_bytes())
    result = subprocess.run([str(raven), "--run-process", "--execution=native", str(client)], capture_output=True, text=True,
                            env=dict(os.environ, RAVEN_PREFIX=str(prefix)), timeout=60)
    if result.returncode or "Native entry returned 0 " not in result.stdout:
        raise RuntimeError(f"the copy in {system} was loaded instead of Raven's C runtime: {result.returncode}, {result.stdout!r}, {result.stderr!r}")
    print("Raven's C runtime answers a program's imports despite a copy in the system directory")


if __name__ == "__main__":
    main()
