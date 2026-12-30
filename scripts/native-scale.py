#!/usr/bin/env python3
"""Show a Raven program on a scaled Wayland output.

testdata/native_loader/scaled_output_client.c covers an output of 1400x700 pixels at 175% with stripes of one pixel. Built as a program that
is aware of the scale, each stripe must show on one pixel of the output; built as one that is not, it draws for 800x400 pixels, which the
compositor enlarges.

usage: native-scale.py RAVEN SCALED_OUTPUT_EXE aware|unaware WORKDIR
"""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import time

FAILURES = {
    1: "the program could not say that it is aware of the scale",
    2: "the program is not told the size and the scale of the output",
    4: "the window lost the size of the output",
}


def striped(env):
    """The size of the output and the share of neighbours in the middle row that are a red and a black pixel."""
    image = subprocess.run(["grim", "-t", "ppm", "-o", "HEADLESS-1", "-"], env=env, check=True, capture_output=True, timeout=10).stdout
    _, size, _, pixels = image.split(b"\n", 3)
    width, height = map(int, size.split())
    row = pixels[height // 2 * width * 3:][:width * 3]
    pairs = [{row[at:at + 3], row[at + 3:at + 6]} == {b"\xff\0\0", b"\0\0\0"} for at in range(0, len(row) - 3, 3)]
    return (width, height), sum(pairs) / len(pairs)


def main():
    raven, client, work = (Path(sys.argv[index]).resolve() for index in (1, 2, 4))
    aware = sys.argv[3] == "aware"
    (work / "labwc").mkdir(parents=True, exist_ok=True)
    runtime = Path(tempfile.mkdtemp(prefix="wl-", dir=os.environ.get("TMPDIR", str(work))))
    env = os.environ | {"XDG_RUNTIME_DIR": str(runtime), "WAYLAND_DISPLAY": "wayland-0", "WLR_BACKENDS": "headless", "WLR_RENDERER": "pixman",
                        "WLR_HEADLESS_OUTPUTS": "1", "RAVEN_PREFIX": str(work / "prefix")}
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
            subprocess.run(["wlr-randr", "--output", "HEADLESS-1", "--custom-mode", "1400x700@60Hz", "--scale", "1.75"], env=env, check=True, timeout=10)
            program = subprocess.Popen([str(raven), "--run-process", "--execution=native", "--timeout-ms=60000", "--desktop=wayland",
                                        "--stdio=inherit", str(client)], env=env, stdout=program_log, stderr=subprocess.STDOUT)
            deadline = time.monotonic() + 40
            while "Output filled" not in output() and program.poll() is None:
                if time.monotonic() > deadline:
                    raise SystemExit("the program did not fill the output")
                time.sleep(0.05)
            seen = striped(env) if program.poll() is None else None
            program.wait(timeout=30)
        if "Native entry returned 0 " not in output():
            code = next((int(line.split()[3]) for line in output().splitlines() if line.startswith("Native entry returned ")), None)
            raise SystemExit(FAILURES.get(code, f"the program ended with {code}: {output()[-500:]!r}"))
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
