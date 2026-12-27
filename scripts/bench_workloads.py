"""The workloads of scripts/benchmark-suite.py, in the groups that run on one machine each.

A workload takes a runtime, a fresh prefix and the directory of programs provision-benchmark.py made, and gives its figures by name, each
with its unit. It raises Failure when the program did not do its work."""

import re
import shutil
import statistics
import subprocess
import time

from bench_measure import Failure, run, window

QUERY = "WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c WHERE x<8000000) SELECT count(*) FROM c;"


def first_run(runtime, prefix, programs):
    """A program's first run ever, which makes the prefix."""
    empty = prefix.with_name(prefix.name + "-empty") / "prefix"
    empty.parent.mkdir()
    try:
        data = run(runtime, empty, runtime.command(programs / "startup.exe"), cwd=programs, timeout=300)
    finally:
        runtime.finish(empty)
        shutil.rmtree(empty.parent, ignore_errors=True)
    return {"first run, new prefix": (data["wall"], "s")}


def startup(runtime, prefix, programs):
    """A program that returns at once: with nothing of the runtime running, then with what the runtime keeps between programs."""
    command, env = runtime.command(programs / "startup.exe"), runtime.environment(prefix)
    cold = run(runtime, prefix, command, cwd=programs)
    if not runtime.raven:
        # The server that stays would hold a pipe open.
        subprocess.run([str(runtime.server), "-p"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60, check=False)
    warm = []
    for _ in range(11):
        start = time.perf_counter()
        code = subprocess.run(command, env=env, cwd=programs, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                              timeout=60, check=False).returncode
        if code:
            raise Failure(f"exit {code}")
        warm.append(time.perf_counter() - start)
    return {"start, nothing running": (cold["wall"], "s"), "start, already running": (statistics.median(warm[1:]), "s")}


def sqlite(runtime, prefix, programs):
    data = run(runtime, prefix, runtime.command(programs / "sqlite3.exe", [":memory:", QUERY]), cwd=programs)
    if "8000000" not in data["said"].split():
        raise Failure("wrong result: " + data["said"][-200:])
    return {"SQLite query": (data["wall"], "s"), "SQLite query, processor": (data["cpu"], "s")}


def compression(runtime, prefix, programs):
    archive = prefix / "drive_c/bench.7z"
    program = programs / "7za.exe"
    packed = run(runtime, prefix, runtime.command(program, ["a", "-mx=5", "-mmt=2", r"C:\bench.7z", "Z:" + str(programs / "corpus.txt")]), cwd=programs)
    if not archive.is_file():
        raise Failure("no archive: " + packed["said"][-200:])
    tested = run(runtime, prefix, runtime.command(program, ["t", "-mmt=2", r"C:\bench.7z"]), cwd=programs)
    if "Everything is Ok" not in tested["said"]:
        raise Failure("damaged archive: " + tested["said"][-200:])
    return {"7-Zip compression": (packed["wall"], "s"), "7-Zip compression, processor": (packed["cpu"], "s"), "7-Zip extraction": (tested["wall"], "s")}


def timed_calls(name, desktop=False):
    """A program that times its own calls and prints "bench NAME NANOSECONDS" for each."""
    def workload(runtime, prefix, programs):
        said = run(runtime, prefix, runtime.command(programs / name, desktop=desktop), cwd=programs)["said"]
        figures = re.findall(r"^(?:bench|hotpath) (\w+) ([\d.]+)\r?$", said, re.M)
        if not re.search(r"^(?:bench|hotpath) done\r?$", said, re.M):
            raise Failure(said[-200:].strip())
        # A call under a nanosecond is one the compiler or the library made nothing of.
        return {figure: (float(value), "ns") for figure, value in figures if float(value)}
    return workload


