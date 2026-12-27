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


def frames(name, label):
    """A program that times its own frames and writes their number and microseconds to a file named after it."""
    def workload(runtime, prefix, programs):
        folder = programs / "direct3d"
        run(runtime, prefix, runtime.command(folder / f"{name}.exe", desktop=True), cwd=folder, direct3d=True)
        result = prefix / f"drive_c/{name}.txt"
        fields = result.read_text().split() if result.is_file() else []
        if len(fields) < 2 or not all(field.isdigit() for field in fields[:2]):
            raise Failure("no figures: " + " ".join(fields))
        return {label: (int(fields[0]) / (int(fields[1]) / 1e6), "fps")}
    return workload


def classicube(runtime, prefix, programs):
    """The game itself, which writes beside it the frames per second of ten seconds of play and ends."""
    game = prefix / "game"
    shutil.copytree(programs / "classicube", game)
    result, settings = game / "bench_fps.txt", game / "bench_config.txt"
    try:
        run(runtime, prefix, runtime.command(game / "ClassiCube.exe", ["--singleplayer"], desktop=True, directory=game), cwd=game, direct3d=True,
            timeout=90)
    except Failure as failure:
        raise Failure(f"{'played to the end' if result.is_file() else 'did not play to the end'}, {failure}") from failure
    # Unlimited frames, the view and the window asked for: a run with other settings is another workload.
    if not result.is_file() or not settings.is_file() or settings.read_text().split() != "1 128 64 128 640 480".split():
        raise Failure("the game did not play with the settings asked for")
    return {"ClassiCube": (float(result.read_text()), "fps")}


def shown(name, data):
    return {f"{name} window": (data["window"], "s"), f"{name}, processor": (data["cpu"], "s"), f"{name}, memory": (data["memory"], "MiB")}


def notepad_plus_plus(runtime, prefix, programs):
    folder = programs / "npp"
    return shown("Notepad++", window(runtime, prefix, runtime.command(folder / "notepad++.exe", desktop=True), r"Notepad\+\+", cwd=folder))


def installer(name, file, arguments, target, title):
    """An application's own installer, run silently, and the application it installed."""
    def workload(runtime, prefix, programs):
        program = programs / file
        if program.suffix == ".msi":
            arguments_, program = ["/i", "Z:" + str(program).replace("/", "\\"), *arguments], runtime.system_program("msiexec")
        else:
            arguments_ = arguments
        # 194 is the low byte of 3010: installed, a restart is due.
        data = run(runtime, prefix, runtime.command(program, arguments_, desktop=True), cwd=programs, timeout=300, codes=(0, 194))
        installed = prefix / "drive_c/Program Files" / target
        if not installed.is_file():
            raise Failure("nothing installed: " + data["said"][-200:])
        figures = window(runtime, prefix, runtime.command(installed, desktop=True), title, cwd=installed.parent)
        return {f"{name} setup": (data["wall"], "s")} | shown(name, figures)
    return workload


GROUPS = {
    "programs": (first_run, startup, sqlite, compression),
    "calls": (timed_calls("hotpath.exe"), timed_calls("files.exe"), timed_calls("desktop.exe", desktop=True)),
    "graphics": (frames("present_rate", "Direct3D 11 presents"), frames("game_load9", "Direct3D 9 game frame"),
                 frames("game_load", "Direct3D 11 game frame"), frames("game_load12", "Direct3D 12 game frame"), classicube),
    "applications": (notepad_plus_plus,
                     installer("7-Zip", "7zip.exe", ["/S"], "7-Zip/7zFM.exe", r"."),
                     installer("7-Zip (msi)", "7zip.msi", ["/qn"], "7-Zip/7zFM.exe", r"."),
                     installer("Notepad++ installed", "npp.exe", ["/S"], "Notepad++/notepad++.exe", r"Notepad\+\+"),
                     installer("WinMerge", "winmerge.exe", ["/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"], "WinMerge/WinMergeU.exe", r"WinMerge")),
}
