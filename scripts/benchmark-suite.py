#!/usr/bin/env python3
"""Measure Raven, Wine and Soda on the same programs and machine, for .github/workflows/benchmark.yml.

Every trial starts from a fresh prefix. The runtimes take turns and each trial begins with another one, so a change in the machine's load
weighs on all of them. A trial that fails is kept with its reason; a runtime that fails a workload twice in a row is not asked again.

usage: benchmark-suite.py GROUP PROGRAMS WORK RESULT --runtime NAME=PROGRAM... [--repeats N]
"""

import argparse
import json
from pathlib import Path
import platform
import shutil
import subprocess
import time

from bench_measure import Failure
from bench_runtimes import Runtime
from bench_workloads import GROUPS
import labwc_session


def trial(runtime, workload, prefix, programs):
    try:
        runtime.fresh(prefix)
        return workload(runtime, prefix, programs), None
    except (Failure, OSError, ValueError, subprocess.SubprocessError) as error:
        return {}, str(error)
    finally:
        runtime.finish(prefix)
        shutil.rmtree(prefix, ignore_errors=True)


def measure(runtimes, workloads, programs, work, repeats):
    trials = []
    for number, workload in enumerate(workloads):
        failed = dict.fromkeys(runtimes, 0)
        for index in range(repeats):
            turn = index % len(runtimes)
            for runtime in runtimes[turn:] + runtimes[:turn]:
                if failed[runtime] == 2:
                    continue
                start = time.monotonic()
                figures, failure = trial(runtime, workload, work / f"{runtime.name}-{number}-{index}", programs)
                failed[runtime] = failed[runtime] + 1 if failure else 0
                trials.append({"workload": number, "runtime": runtime.name, "trial": index, "figures": figures, "failure": failure})
                print(f"{number} {runtime.name} {index} {time.monotonic() - start:.1f} s {failure or figures}", flush=True)
    return trials


def processor():
    names = [line.split(":", 1)[1].strip() for line in Path("/proc/cpuinfo").read_text().splitlines() if line.startswith("model name")]
    return f"{names[0] if names else platform.machine()}, {len(names)} threads"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("group", choices=GROUPS)
    for name in ("programs", "work", "result"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    parser.add_argument("--runtime", action="append", required=True, metavar="NAME=PROGRAM")
    parser.add_argument("--repeats", type=int, default=5)
    args = parser.parse_args()
    args.work.mkdir(parents=True)
    with (args.work / "labwc.log").open("wb") as log:
        compositor = labwc_session.start(log, False)
        try:
            # A window as large as the 1280x720 frames of the scenes, with its title, fits on this screen. On a smaller one a runtime may
            # shrink the window and then scales each frame, which another does not.
            if args.group == "graphics":
                subprocess.run(["wlr-randr", "--output", "HEADLESS-1", "--custom-mode", "1920x1080@60Hz"],
                               env=labwc_session.environment(False), check=True, timeout=10)
            runtimes = []
            for name, program in (value.split("=", 1) for value in args.runtime):
                runtime = Runtime(name, Path(program).absolute(), args.work)
                runtime.prepare(args.programs / "startup.exe")
                runtimes.append(runtime)
            trials = measure(runtimes, GROUPS[args.group], args.programs, args.work, args.repeats)
        finally:
            if compositor:
                compositor.terminate()
                compositor.wait(10)
    args.result.write_text(json.dumps({"group": args.group, "processor": processor(), "trials": trials, "runtimes": {
        runtime.name: {"version": runtime.version, "ntsync": runtime.ntsync} for runtime in runtimes}}, indent=1) + "\n")


if __name__ == "__main__":
    main()
