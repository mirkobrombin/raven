#!/usr/bin/env python3
"""Check that the pointer over a program's window shows the program's own cursor, at its hot spot.

testdata/native_loader/cursor_client.c covers the screen with a green window. Its "still" cursor is a magenta square of 32 by 32 pixels
with its hot spot at (8, 12). The "animated" one takes turns between magenta and cyan, hot spot (5, 7), while the program sleeps without
looking at its messages. The captures include the pointer: labwc draws it for grim -c, and Xvfb into the screen it saves.

usage: native-cursor.py RAVEN CLIENT wayland|x11 still|animated WORKDIR [VIRTUAL_POINTER]
"""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import time

from PIL import Image

from x11_session import X11Session

SIZE, POINT, SIDE = (1280, 720), (600, 400), 32
HOT_SPOTS = {"still": (8, 12), "animated": (5, 7)}
COLORS = {"magenta": (255, 0, 255), "cyan": (0, 255, 255)}


class WaylandSession:
    def __init__(self, work, pointer):
        self.work, self.pointer = work, pointer
        self.compositor = self.held = None

    def environment(self):
        return {"XDG_RUNTIME_DIR": str(self.runtime), "WAYLAND_DISPLAY": "wayland-0"}

    def __enter__(self):
        self.runtime = Path(tempfile.mkdtemp(prefix="wl-", dir=os.environ.get("TMPDIR", str(self.work))))
        env = os.environ | self.environment()
        with (self.work / "compositor.log").open("wb") as log:
            self.compositor = subprocess.Popen(["labwc"], stdout=log, stderr=log, env=env | {
                "WLR_BACKENDS": "headless", "WLR_RENDERER": "pixman", "WLR_HEADLESS_OUTPUTS": "1"})
        deadline = time.monotonic() + 10
        while not (self.runtime / "wayland-0").exists():
            if self.compositor.poll() is not None or time.monotonic() > deadline:
                raise SystemExit("isolated compositor did not start")
            time.sleep(0.05)
        subprocess.run(["wlr-randr", "--output", "HEADLESS-1", "--custom-mode", "%dx%d@60Hz" % SIZE], env=env, check=True, timeout=10)
        return self

    def move(self):
        self.held = subprocess.Popen([self.pointer, *map(str, SIZE), "--stay", *map(str, POINT)], env=os.environ | self.environment(),
                                     stdin=subprocess.PIPE)

    def capture(self, path):
        subprocess.run(["grim", "-c", str(path)], env=os.environ | self.environment(), check=True, timeout=10)
        return Image.open(path).convert("RGB")

    def __exit__(self, *details):
        if self.held:
            self.held.stdin.close()
            self.held.wait(timeout=10)
        self.compositor.kill()
        self.compositor.wait(timeout=10)
        shutil.rmtree(self.runtime)


class XSession(X11Session):
    def move(self):
        subprocess.run(["xdotool", "mousemove", *map(str, POINT)], env=os.environ | self.environment(), check=True, timeout=10)


def box(image, color):
    """Where the pixels of a colour lie, and how many there are."""
    found = [(x, y) for y in range(POINT[1] - 60, POINT[1] + 60) for x in range(POINT[0] - 60, POINT[0] + 60) if image.getpixel((x, y)) == color]
    if not found:
        return None
    return min(x for x, _ in found), min(y for _, y in found), max(x for x, _ in found) + 1, max(y for _, y in found) + 1, len(found)


def main():
    raven, client = (Path(argument).resolve() for argument in sys.argv[1:3])
    backend, mode, work = sys.argv[3], sys.argv[4], Path(sys.argv[5]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    session = WaylandSession(work, sys.argv[6]) if backend == "wayland" else XSession(work / "x11", SIZE)
    wanted = {"magenta"} if mode == "still" else set(COLORS)
    expected = POINT[0] - HOT_SPOTS[mode][0], POINT[1] - HOT_SPOTS[mode][1]
    guest = None
    with session, (work / "guest.log").open("wb") as log:
        env = os.environ | {"RAVEN_PREFIX": str(work / "prefix"), "RAVEN_TRACE_DEBUG": "1"}
        for key in ("WAYLAND_DISPLAY", "MANGOHUD", "LD_PRELOAD"):
            env.pop(key, None)
        env |= session.environment()
        text = lambda: (work / "guest.log").read_text(errors="replace")
        try:
            guest = subprocess.Popen([str(raven), "--run-process", "--execution=native", "--timeout-ms=40000", f"--desktop={backend}", str(client), "--", mode],
                                     env=env, stdout=log, stderr=subprocess.STDOUT)
            deadline = time.monotonic() + 20
            while "Cursor window shown" not in text():
                if guest.poll() is not None or time.monotonic() > deadline:
                    raise SystemExit("the program did not show its window: " + text()[-1500:])
                time.sleep(0.05)
            time.sleep(0.5)
            session.move()
            seen, last = set(), None
            deadline = time.monotonic() + 10
            while seen != wanted:
                if guest.poll() is not None or time.monotonic() > deadline:
                    raise SystemExit(f"the pointer showed {sorted(seen)} of {sorted(wanted)}, last {last}: " + text()[-1500:])
                time.sleep(0.1)
                image = session.capture(work / "screen.png")
                for color in wanted - seen:
                    last = box(image, COLORS[color]) or last
                    if last and last[4] == SIDE * SIDE and last[2] - last[0] == SIDE and last[3] - last[1] == SIDE and \
                            box(image, COLORS[color]) == last:
                        if max(abs(last[0] - expected[0]), abs(last[1] - expected[1])) > 1:
                            raise SystemExit(f"the cursor lies at {last[:2]}, not at {expected}")
                        seen.add(color)
                        break
            if mode == "animated" and "Cursor program busy" not in text():
                raise SystemExit("the program was not busy while its cursor moved")
            print(f"{backend}: the {mode} cursor of the program is on the screen with its hot spot at the pointer")
        finally:
            if guest and guest.poll() is None:
                guest.kill()
                guest.wait(timeout=10)


if __name__ == "__main__":
    main()
