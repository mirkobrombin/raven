#!/usr/bin/env python3
"""Show a Raven program on a Wayland desktop of two monitors.

testdata/native_loader/monitor_change_client.c opens a window on the first monitor, which the compositor puts on the second one: the program
must find it there, at the same place of the monitor. Its popup that covers the second monitor must then fill that one alone.

usage: native-monitors.py RAVEN MONITOR_CHANGE_EXE WORKDIR
"""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import time

CONFIGURATION = """<?xml version="1.0"?>
<labwc_config><windowRules><windowRule title="beside"><action name="MoveToOutput" output="HEADLESS-2"/></windowRule></windowRules></labwc_config>
"""
FAILURES = {
    1: "the program does not see the two monitors",
    3: "the compositor put the window on the second monitor and the program did not notice",
    4: "the window did not keep its place on the monitor",
    5: "the popup left the monitor it covers",
}


def red(env, output):
    """The share of an output that shows the program's color."""
    image = subprocess.run(["grim", "-t", "ppm", "-o", output, "-"], env=env, check=True, capture_output=True, timeout=10).stdout
    pixels = image.split(b"\n", 3)[3]
    return sum(pixels[at:at + 3] == b"\xff\0\0" for at in range(0, len(pixels), 300)) * 300 / len(pixels)


def main():
    raven, client, work = (Path(argument).resolve() for argument in sys.argv[1:4])
    (work / "labwc").mkdir(parents=True, exist_ok=True)
    (work / "labwc" / "rc.xml").write_text(CONFIGURATION)
    runtime = Path(tempfile.mkdtemp(prefix="wl-", dir=os.environ.get("TMPDIR", str(work))))
    env = os.environ | {"XDG_RUNTIME_DIR": str(runtime), "WAYLAND_DISPLAY": "wayland-0", "WLR_BACKENDS": "headless", "WLR_RENDERER": "pixman",
                        "WLR_HEADLESS_OUTPUTS": "2", "RAVEN_PREFIX": str(work / "prefix")}
    for key in ("DISPLAY", "MANGOHUD", "LD_PRELOAD"):
        env.pop(key, None)
    compositor = program = None
    output = lambda: (work / "program.log").read_text(errors="replace")
    try:
        with (work / "compositor.log").open("wb") as log, (work / "program.log").open("w") as program_log:
            compositor = subprocess.Popen(["labwc", "-C", str(work / "labwc")], env=env, stdout=log, stderr=log)
            deadline = time.monotonic() + 10
            while not (runtime / "wayland-0").exists():
                if compositor.poll() is not None or time.monotonic() > deadline:
                    raise SystemExit("isolated compositor did not start")
                time.sleep(0.05)
            subprocess.run(["wlr-randr", "--output", "HEADLESS-1", "--custom-mode", "1280x720@60Hz", "--pos", "0,0",
                            "--output", "HEADLESS-2", "--custom-mode", "800x600@60Hz", "--pos", "1280,0"], env=env, check=True, timeout=10)
            program = subprocess.Popen([str(raven), "--run-process", "--execution=native", "--timeout-ms=60000", "--desktop=wayland",
                                        "--stdio=inherit", str(client)], env=env, stdout=program_log, stderr=subprocess.STDOUT)
            deadline = time.monotonic() + 40
            while "Second monitor filled" not in output() and program.poll() is None:
                if time.monotonic() > deadline:
                    raise SystemExit("the program did not fill the second monitor")
                time.sleep(0.05)
            shares = [red(env, name) for name in ("HEADLESS-1", "HEADLESS-2")] if program.poll() is None else None
            program.wait(timeout=30)
        if "Native entry returned 0 " not in output():
            code = next((int(line.split()[3]) for line in output().splitlines() if line.startswith("Native entry returned ")), None)
            raise SystemExit(FAILURES.get(code, f"the program ended with {code}: {output()[-500:]!r}"))
        if not shares or shares[0] > 0.01 or shares[1] < 0.99:
            raise SystemExit(f"the popup covers {shares} of the two monitors instead of the second one alone")
        print("the window followed the compositor to the second monitor, and the popup filled that one alone")
    finally:
        for process in (program, compositor):
            if process is not None and process.poll() is None:
                process.kill()
                process.wait(timeout=10)
        shutil.rmtree(runtime, ignore_errors=True)


if __name__ == "__main__":
    main()
