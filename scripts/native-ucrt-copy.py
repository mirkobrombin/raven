#!/usr/bin/env python3
"""Check that the C runtime stays Raven's when another ucrtbase.dll lies beside the program or in the prefix's system directory.

Programs ship Microsoft's copy and the Visual C++ redistributable installs it. The client imports functions a copy that exports nothing
cannot answer.

usage: native-ucrt-copy.py RAVEN CLIENT WORK_FOLDER SYSTEM_SUBFOLDER
"""

import os
from pathlib import Path
import shutil
import subprocess
import sys


def main():
    raven, client, work, system = map(Path, sys.argv[1:])
    shutil.rmtree(work, ignore_errors=True)
    for place in ("program", "system"):
        folder, prefix = work / place, work / f"{place}-prefix"
        installed = prefix / "drive_c/windows" / system
        folder.mkdir(parents=True)
        installed.mkdir(parents=True)
        program = folder / client.name
        shutil.copyfile(client, program)
        # A well-formed module of the right width that exports nothing the client imports.
        shutil.copyfile(client, (folder if place == "program" else installed) / "ucrtbase.dll")
        result = subprocess.run([str(raven), "--run-process", "--execution=native", str(program)], capture_output=True, text=True,
                                env=dict(os.environ, RAVEN_PREFIX=str(prefix)), timeout=60)
        if result.returncode or "Native entry returned 0 " not in result.stdout:
            raise RuntimeError(f"the copy in the {place} folder was loaded: {result.returncode}, {result.stdout!r}, {result.stderr!r}")
    print("Raven's C runtime answers a program's imports whatever copies lie around")


if __name__ == "__main__":
    main()
