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


def judge(code: int | None, said: str) -> dict:
    """What a part came to: it has to reach its end, where it says how many checks it made."""
    ends = [tuple(map(int, end)) for end in SUMMARY.findall(said)]
    outcome = "time" if code is None else "crash" if not ends or "unhandled exception" in said else "failures" if any(end[2] for end in ends) else "clean"
    return {"outcome": outcome, "checks": sum(end[0] for end in ends), "failures": sum(end[2] for end in ends)}


class Runtime:
    """A runtime, the variable that names its prefix, what ends it, a prefix to begin with, none for an empty one, and what comes before the
    words of the program."""

    def __init__(self, name: str, command: list[str], prefix: str, environment: dict[str, str], ending: list[str], fresh: Path | None = None,
                 before_words: tuple[str, ...] = ()):
        self.name, self.command, self.prefix, self.environment, self.ending, self.fresh = name, command, prefix, environment, ending, fresh
        self.before_words = before_words

    def make_fresh(self, setup: list[str], environment: dict[str, str], work: Path) -> None:
        code, said, _ = run(setup, {**self.environment, **environment, self.prefix: str(self.fresh)}, SETUP_SECONDS, work)
        subprocess.run(self.ending, env={**self.environment, self.prefix: str(self.fresh)}, check=False, timeout=60)
        if code != 0:
            sys.exit(f"{self.name}: no prefix, exit code {code}: {said}")

    def try_parts(self, test: Path, parts: list[str], work: Path, logs: Path) -> dict[str, dict]:
        prefix, results = work / f"prefix-{self.name}", {}
        shutil.rmtree(prefix, ignore_errors=True)
        if self.fresh:
            shutil.copytree(self.fresh, prefix, symlinks=True)
        environment = {**self.environment, self.prefix: str(prefix)}
        for part in parts:
            code, said, missed = run([*self.command, str(test), *self.before_words, part], environment, PART_SECONDS, work)
            results[part] = judge(code, said) | ({"missed": missed} if missed else {})
            if results[part]["outcome"] != "clean":
                (logs / f"{test.stem}-{part}.{self.name}.txt").write_text(said)
        if self.ending:
            subprocess.run(self.ending, env=environment, check=False, timeout=60, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        shutil.rmtree(prefix, ignore_errors=True)
        return results


def parts_of(runtime: Runtime, test: Path, work: Path) -> list[str]:
    environment = {**runtime.environment, runtime.prefix: str(runtime.fresh)}
    code, said, _ = run([*runtime.command, str(test), "--list"], environment, PART_SECONDS, work)
    parts = re.findall(r"^ +(\S+)$", said.partition("Valid test names:")[2], re.M)
    if not parts:
        print(f"{test.stem}: no list of parts, exit code {code}: {said[-600:]}", flush=True)
    return parts


def direct3d_of(width: str) -> dict[str, str]:
    """Where the Direct3D libraries are for a Raven taken from a build; a released one has them beside it."""
    kept = Path(os.environ.get("COMPONENTS", "")) / "graphics"
    folders = [kept / name / f"pe{'64' if width == 'x64' else '32'}" for name in ("dxvk", "vkd3d-proton")]
    return {"RAVEN_D3D_DIRECTORY": ":".join(map(str, folders))} if all(folder.is_dir() for folder in folders) else {}


def score(tree: Path, raven: Path, work: Path, shard: int, shards: int, modules: list[str]) -> None:
    work.mkdir(parents=True, exist_ok=True)
    log = (work / "labwc.log").open("wb")
    compositor = labwc_session.start(log, False)
    base = {**os.environ, "WINEDEBUG": "-all", "WINEDLLOVERRIDES": "winemenubuilder.exe=d", "WINETEST_REPORT_SUCCESS": "0"}
    base.update(labwc_session.environment(False))
    wine = Runtime("wine", [str(tree / "bin/wine")], "WINEPREFIX", base, [str(tree / "bin/wineserver"), "-k"], work / "prefix-fresh")
    ours = {width: Runtime("raven", [str(raven), "--run-process", "--execution=native", "--stdio=inherit"], "RAVEN_PREFIX",
                           {**base, "RAVEN_CONTINUE_UNIMPLEMENTED": "1", **direct3d_of(width)}, [], before_words=("--",)) for width in WIDTHS}
    figures = {}
    try:
        # Without these two the setup of a prefix does not ask whether to download them.
        wine.make_fresh([str(tree / "bin/wine"), "wineboot", "--init"], {"WINEDLLOVERRIDES": "mscoree,mshtml,winemenubuilder.exe="}, work)
        jobs = [(width, name) for width in WIDTHS for name in sorted(tests_of(tree / "lib/wine" / WIDTHS[width] / "winetest.exe"))]
        for number, (width, name) in enumerate(jobs):
            stem = name.removesuffix(".exe")
            if stem in LEFT_OUT or (modules and stem.removesuffix("_test") not in modules) or (not modules and number % shards != shard - 1):
                continue
            program = tree / "lib/wine" / WIDTHS[width] / "winetest.exe"
            start, size = tests_of(program)[name]
            logs = work / "logs" / width
            logs.mkdir(parents=True, exist_ok=True)
            test = work / "desk" / name
            shutil.rmtree(test.parent, ignore_errors=True)
            test.parent.mkdir()
            with program.open("rb") as source:
                source.seek(start)
                test.write_bytes(source.read(size))
            began = time.monotonic()
            parts = parts_of(wine, test, work)
            figures[f"{stem.removesuffix('_test')} {width}"] = {
                runtime.name: runtime.try_parts(test, parts, work, logs) for runtime in (wine, ours[width])}
            test.unlink(missing_ok=True)
            print(f"{stem} {width}: {len(parts)} parts, {time.monotonic() - began:.0f} s", flush=True)
            (work / "score.json").write_text(json.dumps(figures, indent=1))
    finally:
        if compositor:
            compositor.terminate()
            compositor.wait()
        shutil.rmtree(work / "prefix-fresh", ignore_errors=True)
    if not any(parts for results in figures.values() for parts in results.values()):
        sys.exit("No test told its parts.")


def report(directories: list[Path]) -> None:
    figures = {}
    for directory in directories:
        for file in sorted(directory.rglob("score.json")):
            figures.update(json.loads(file.read_text()))
    totals = {runtime: collections.Counter() for runtime in ("wine", "raven")}
    rows = []
    for test, results in sorted(figures.items()):
        behind = [part for part, result in results["wine"].items() if result["outcome"] == "clean" and results["raven"][part]["outcome"] != "clean"]
        ahead = [part for part, result in results["raven"].items() if result["outcome"] == "clean" and results["wine"][part]["outcome"] != "clean"]
        for runtime, parts in results.items():
            totals[runtime].update(result["outcome"] for result in parts.values())
            totals[runtime]["parts"] += len(parts)
        clean = {runtime: sum(result["outcome"] == "clean" for result in parts.values()) for runtime, parts in results.items()}
        rows.append((len(behind), test, len(results["wine"]), clean, behind, ahead))
    print("## Conformance tests\n\n| | Parts | Clean | With failures | Crashed | Out of time |\n|---|---:|---:|---:|---:|---:|")
    for runtime, name in (("raven", "Raven"), ("wine", "Wine")):
        count = totals[runtime]
        print(f"| {name} | {count['parts']} | {count['clean']} | {count['failures']} | {count['crash']} | {count['time']} |")
    print("\n| Library | Parts | Raven clean | Wine clean | Clean in Wine alone |\n|---|---:|---:|---:|---|")
    for missing, test, parts, clean, behind, _ in sorted(rows, key=lambda row: (-row[0], row[1]))[:SHOWN]:
        if missing:
            print(f"| {test} | {parts} | {clean['raven']} | {clean['wine']} | {', '.join(behind)} |")
    missed = collections.Counter(name for results in figures.values() for result in results["raven"].values() for name in result.get("missed", ()))
    if missed:
        print(f"\nFunctions Raven lacks ({len(missed)}): " + ", ".join(f"{name} ({count})" for name, count in missed.most_common()))
    better = [f"{test} {part}" for _, test, _, _, _, ahead in rows for part in ahead]
    if better:
        print(f"\nClean in Raven alone ({len(better)}): {', '.join(better[:SHOWN * 2])}")


def main() -> None:
    if len(sys.argv) > 2 and sys.argv[1] == "report":
        report([Path(argument) for argument in sys.argv[2:]])
    elif len(sys.argv) > 6 and sys.argv[1] == "run":
        tree, raven, work = (Path(argument).resolve() for argument in sys.argv[2:5])
        score(tree, raven, work, int(sys.argv[5]), int(sys.argv[6]), sys.argv[7:])
    else:
        sys.exit(__doc__)


main()
