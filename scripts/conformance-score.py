#!/usr/bin/env python3
"""Scores Raven, and Wine beside it, with the conformance tests of Wine.

conformance-score.py run WINE_TREE RAVEN WORK SHARD SHARDS [MODULE...]
conformance-score.py report WORK...

WINE_TREE is the usr/local of a daily build of Wine, whose winetest.exe holds the tests of every library; they are taken out of it for the
run and never kept. Each part of each test runs by itself under both runtimes, with a prefix for each test. WORK/score.json has the
figures and WORK/logs what the parts said. The report adds up the figures of the shards.

The figures say where the two differ. They are no gate: some parts fail on every machine without sound, a network or a real screen.
"""

import collections
import json
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import time
from pathlib import Path

import labwc_session

PART_SECONDS = 120
SETUP_SECONDS = 300
SHOWN = 60
MISSED = re.compile(rb"^raven: unimplemented native (?:x86 )?API (\S+)")
SAID = 200_000
WIDTHS = {"x64": "x86_64-windows", "x86": "i386-windows"}
SUMMARY = re.compile(r"^[0-9a-f]+:\S+?:[\d.]* ?(\d+) tests executed \((\d+) marked as todo, (?:\d+ as flaky, )?(\d+) failures?\), (\d+) skipped", re.M)
# Tests that end the session, wait for a person or need another computer.
LEFT_OUT = {"wininet_test", "urlmon_test"}


def tests_of(program: Path) -> dict[str, tuple[int, int]]:
    """The place and size in the file of each resource of the kind TESTRES."""
    data = program.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    sections, optional = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    directories = pe + 24 + (112 if struct.unpack_from("<H", data, pe + 24)[0] == 0x20B else 96)
    root = struct.unpack_from("<I", data, directories + 16)[0]
    table = [struct.unpack_from("<IIII", data, pe + 24 + optional + 40 * index + 8) for index in range(sections)]

    def place(address: int) -> int:
        for _, start, size, offset in table:
            if start <= address < start + size:
                return address - start + offset
        raise ValueError("a resource outside every section")

    base = place(root)

    def entries(offset: int):
        names, numbers = struct.unpack_from("<HH", data, base + offset + 12)
        for index in range(names + numbers):
            yield struct.unpack_from("<II", data, base + offset + 16 + 8 * index)

    def text(name: int) -> str:
        if not name >> 31:
            return str(name)
        at = base + (name & 0x7FFFFFFF)
        return data[at + 2:at + 2 + 2 * struct.unpack_from("<H", data, at)[0]].decode("utf-16le")

    found = {}
    for kind, below in entries(0):
        if text(kind) != "TESTRES":
            continue
        for name, languages in entries(below & 0x7FFFFFFF):
            for _, leaf in entries(languages & 0x7FFFFFFF):
                address, size = struct.unpack_from("<II", data, base + leaf)
                found[text(name).lower()] = (place(address), size)
    return found


def run(command: list[str], environment: dict[str, str], seconds: float, directory: Path) -> tuple[int | None, str, list[str]]:
    """The exit code, none when the time ran out, the end of what the program said, and the functions it missed. The program has a folder of
    its own to work in: some tests clear the one they are in."""
    log, desk = directory / "said.txt", directory / "desk"
    desk.mkdir(exist_ok=True)
    with log.open("wb") as output:
        process = subprocess.Popen(command, env=environment, cwd=desk, stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT, start_new_session=True)
        try:
            code = process.wait(seconds)
        except subprocess.TimeoutExpired:
            code = None
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        process.wait()
    with log.open("rb") as said:
        missed = {found[1].decode() for line in said if (found := MISSED.search(line))}
        said.seek(max(0, log.stat().st_size - SAID))
        return code, said.read().decode("utf-8", "replace").replace("\r", ""), sorted(missed)

