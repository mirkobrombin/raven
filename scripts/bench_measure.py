"""Measures for scripts/benchmark-suite.py: a command that runs to its end, and a program that shows a window.

Run as a program it measures one command in a process of its own, described as JSON on its input. It adopts whatever the command leaves
behind, Wine's server among them, so the processor time holds every process the command started and not only the first."""

import ctypes
import json
import os
from pathlib import Path
import re
import resource
import signal
import subprocess
import sys
import tempfile
import time

import labwc_session
from bench_runtimes import processes_with

PR_SET_CHILD_SUBREAPER = 36
TICKS = os.sysconf("SC_CLK_TCK")


class Failure(Exception):
    """A program that did not do its work, with what it said."""


def adopted():
    return [int(pid) for path in Path("/proc/self/task").glob("*/children") for pid in path.read_text().split()]


def measured(spec):
    ctypes.CDLL(None).prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0)
    # A file and not a pipe: a server that stays would keep a pipe open.
    with tempfile.TemporaryFile() as output:
        start = time.perf_counter()
        process = subprocess.Popen(spec["command"], env=spec["env"], cwd=spec["cwd"], stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT)
        try:
            code = process.wait(spec["timeout"])
        except subprocess.TimeoutExpired:
            process.kill()
            code = None
        wall = time.perf_counter() - start
        if spec["ending"]:
            subprocess.run(spec["ending"], env=spec["env"], capture_output=True, timeout=60, check=False)
        deadline = time.monotonic() + 2
        left_behind = set()
        while True:
            try:
                pid, _ = os.waitpid(-1, os.WNOHANG)
            except ChildProcessError:
                break
            if not pid:
                if time.monotonic() > deadline:
                    for left in adopted():
                        left_behind.add(Path(f"/proc/{left}/comm").read_text().strip())
                        os.kill(left, signal.SIGKILL)
                time.sleep(0.02)
        used = resource.getrusage(resource.RUSAGE_CHILDREN)
        output.seek(0)
        said = output.read().decode(errors="replace")
    return {"wall": wall, "cpu": used.ru_utime + used.ru_stime, "code": code, "said": said[-4000:], "left": sorted(left_behind)}


