#!/usr/bin/env python3
"""Show a Raven program on a scaled Wayland output.

testdata/native_loader/scaled_output_client.c covers an output of 1400x700 pixels at 175% with stripes of one pixel. Built as a program that
is aware of the scale, each stripe must show on one pixel of the output; built as one that is not, it draws for 800x400 pixels, which the
compositor enlarges. testdata/native_loader/mixed_scales_client.c does the same on that output beside one at 100%, after the compositor moved a
window of it there; testdata/native_loader/dialog_scale_client.c checks its dialog itself and shows nothing to look at.

usage: native-scale.py RAVEN SCALED_OUTPUT_EXE aware|unaware|beside|hidden WORKDIR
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
    1: "the program could not say that it is aware of the scale",
    2: "the program is not told the size and the scale of the output",
    4: "the window lost the size of the output",
}


def striped(env, output):
    """The size of the output and the share of neighbours in the middle row that are a red and a black pixel."""
    image = subprocess.run(["grim", "-t", "ppm", "-o", output, "-"], env=env, check=True, capture_output=True, timeout=10).stdout
    _, size, _, pixels = image.split(b"\n", 3)
    width, height = map(int, size.split())
    row = pixels[height // 2 * width * 3:][:width * 3]
    pairs = [{row[at:at + 3], row[at + 3:at + 6]} == {b"\xff\0\0", b"\0\0\0"} for at in range(0, len(row) - 3, 3)]
    return (width, height), sum(pairs) / len(pairs)


def main():
    raven, client, work = (Path(sys.argv[index]).resolve() for index in (1, 2, 4))
    aware, hidden = sys.argv[3] != "unaware", sys.argv[3] == "hidden"
    beside = hidden or sys.argv[3] == "beside"
    scaled = "HEADLESS-2" if beside else "HEADLESS-1"
    (work / "labwc").mkdir(parents=True, exist_ok=True)
    (work / "labwc" / "rc.xml").write_text(CONFIGURATION)
    runtime = Path(tempfile.mkdtemp(prefix="wl-", dir=os.environ.get("TMPDIR", str(work))))
    env = os.environ | {"XDG_RUNTIME_DIR": str(runtime), "WAYLAND_DISPLAY": "wayland-0", "WLR_BACKENDS": "headless", "WLR_RENDERER": "pixman",
                        "WLR_HEADLESS_OUTPUTS": "2" if beside else "1", "RAVEN_PREFIX": str(work / "prefix")}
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
            layout = ["--output", "HEADLESS-1", "--custom-mode", "1280x720@60Hz", "--pos", "0,0"] if beside else []
            layout += ["--output", scaled, "--custom-mode", "1400x700@60Hz", "--scale", "1.75"] + (["--pos", "1280,0"] if beside else [])
            subprocess.run(["wlr-randr", *layout], env=env, check=True, timeout=10)
            program = subprocess.Popen([str(raven), "--run-process", "--execution=native", "--timeout-ms=60000", "--desktop=wayland",
                                        "--stdio=inherit", str(client)], env=env, stdout=program_log, stderr=subprocess.STDOUT)
            deadline = time.monotonic() + 40
            while "Output filled" not in output() and program.poll() is None:
                if time.monotonic() > deadline:
                    raise SystemExit("the program did not fill the output")
                time.sleep(0.05)
            seen = striped(env, scaled) if program.poll() is None else None
            program.wait(timeout=30)
        if code := program.returncode:
            raise SystemExit((not beside and FAILURES.get(code)) or f"the program ended with {code}: {output()[-500:]!r}")
        if hidden:
            print("the program found the scale of each output")
            return
        if not seen or seen[0] != (1400, 700):
            raise SystemExit(f"the output does not have the size it was given: {seen}")
        if aware and seen[1] < 0.99:
            raise SystemExit(f"only {seen[1]:.0%} of the stripes show on a pixel of their own")
        if not aware and seen[1] > 0.9:
            raise SystemExit("the stripes of a program that does not know the scale are not enlarged")
        print(f"{seen[1]:.0%} of the stripes show on a pixel of their own")
    finally:
        for process in (program, compositor):
            if process is not None and process.poll() is None:
                process.kill()
                process.wait(timeout=10)
        shutil.rmtree(runtime, ignore_errors=True)


if __name__ == "__main__":
    main()
