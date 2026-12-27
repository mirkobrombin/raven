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


def run(runtime, prefix, command, *, cwd, timeout=180, direct3d=False, codes=(0,)):
    """Runs `command` to its end; its seconds, processor seconds and output. Raises Failure when it does not end well."""
    spec = {"command": command, "env": runtime.environment(prefix, direct3d), "cwd": str(cwd), "timeout": timeout,
            "ending": runtime.ending()}
    result = subprocess.run([sys.executable, __file__], input=json.dumps(spec), capture_output=True, text=True, timeout=timeout + 120, check=False)
    if result.returncode:
        raise RuntimeError(result.stderr)
    data = json.loads(result.stdout)
    if data["left"]:
        print("  still running two seconds later:", *data["left"], flush=True)
    if data["code"] not in codes:
        reason = "did not end in time" if data["code"] is None else f"exit {data['code']}"
        raise Failure(f"{reason}: {data['said'][-300:].strip()}")
    return data


def titles():
    listed = subprocess.run(["wlrctl", "toplevel", "list"], env=labwc_session.environment(False), capture_output=True, text=True, timeout=10, check=False)
    return [line.split(": ", 1)[-1] for line in listed.stdout.splitlines()]


def usage(pids):
    """Processor seconds, and MiB of memory with each shared page divided among the processes that share it."""
    cpu, memory = 0.0, 0.0
    for pid in pids:
        try:
            fields = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
            cpu += sum(int(value) for value in fields[11:15]) / TICKS
            memory += int(re.search(r"^Pss:\s+(\d+)", Path(f"/proc/{pid}/smaps_rollup").read_text(), re.M)[1]) / 1024
        except (OSError, TypeError):
            continue
    return cpu, memory


def window(runtime, prefix, command, title, *, cwd, timeout=90):
    """Starts `command` and waits for a window whose title matches; the seconds until then, and what its processes use at that moment."""
    with tempfile.TemporaryFile() as output:
        start = time.perf_counter()
        process = subprocess.Popen(command, env=runtime.environment(prefix), cwd=cwd, stdin=subprocess.DEVNULL, stdout=output, stderr=output)
        try:
            while time.perf_counter() - start < timeout:
                if any(re.search(title, shown) for shown in titles()):
                    shown = time.perf_counter() - start
                    cpu, memory = usage(processes_with(runtime.marker))
                    return {"window": shown, "cpu": cpu, "memory": memory}
                if process.poll() is not None and not processes_with(runtime.marker):
                    break
                time.sleep(0.02)
            output.seek(0)
            raise Failure("no window: " + output.read().decode(errors="replace")[-300:].strip())
        finally:
            runtime.finish(prefix)
            process.wait(30)


if __name__ == "__main__":
    print(json.dumps(measured(json.load(sys.stdin))))
