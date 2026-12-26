#!/usr/bin/env python3
"""Run the printing fixture with a printer that saves its jobs in a folder, and read the PDF file it was given. With "dialogs" as the last
argument the fixture is the one of the print dialogs, which prints nothing; with "lists" the one of the spooler's lists."""

import os
import pathlib
import re
import shutil
import subprocess
import sys


def unpack(data):
    out, at = bytearray(), 0
    while at < len(data) and data[at] != 128:
        length = data[at]
        if length < 128:
            out += data[at + 1:at + length + 2]
            at += length + 2
        else:
            out += data[at + 1:at + 2] * (257 - length)
            at += 2
    return bytes(out)


def main():
    raven, client, work = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    prefix, jobs = work / "prefix", work / "jobs"
    prefix.mkdir(parents=True)
    jobs.mkdir()
    (prefix / "sandbox.conf").write_text(f"write {jobs}\nprinter Office\tfile:{jobs}\n")
    environment = {**os.environ, "RAVEN_PREFIX": str(prefix)}
    lists = sys.argv[4:] == ["lists"]
    result = subprocess.run([raven, "--run-process", "--execution=native", *(["--stdio=inherit"] if lists else []), client], capture_output=True, text=True, timeout=60, env=environment)
    output = result.stdout + result.stderr
    if lists:
        # The fixture compares its lines with what Windows says of them.
        print(output)
        return
    if "Native entry returned 0 " not in output:
        sys.exit(f"the fixture failed:\n{output}")
    files = sorted(jobs.iterdir())
    if sys.argv[4:] == ["dialogs"]:
        if files:
            sys.exit("the dialogs printed something")
        return
    if len(files) != 1 or files[0].suffix != ".pdf":
        sys.exit(f"expected one PDF file, found {[file.name for file in files]}")
    data = files[0].read_bytes()
    boxes = [tuple(map(float, box)) for box in re.findall(rb"/MediaBox \[0 0 ([\d.]+) ([\d.]+)\]", data)]
    places = [tuple(map(float, place)) for place in re.findall(rb"q ([\d.]+) 0 0 ([\d.]+) ([\d.]+) ([\d.]+) cm", data)]
    images = [(space, unpack(stream)) for space, stream in re.findall(rb"/ColorSpace /(\w+) .*?stream\n(.*?)\nendstream", data, re.S)]
    # The sheets in points: A4 upright and turned.
    if [(round(across), round(down)) for across, down in boxes] != [(595, 842), (842, 595)]:
        sys.exit(f"the sheets are {boxes}")
    # Half an inch, an inch from the left and two inches from the top.
    width, height, left, bottom = places[0]
    if (width, height, left) != (36.0, 36.0, 72.0) or abs(boxes[0][1] - bottom - height - 144) > 0.1:
        sys.exit(f"the first square lies at {places[0]}")
    if images[0] != (b"DeviceGray", bytes(150 * 150)):
        sys.exit("the first square is not black")
    # An inch, an inch from the left and two inches from the top.
    width, height, left, bottom = places[1]
    if max(abs(width - 72), abs(height - 72), abs(left - 72), abs(boxes[1][1] - bottom - height - 144)) > 0.75:
        sys.exit(f"the second square lies at {places[1]}")
    if images[1][0] != b"DeviceRGB" or set(images[1][1][0::3]) != {255} or set(images[1][1][1::3]) != {0}:
        sys.exit("the second square is not red")


if __name__ == "__main__":
    main()
