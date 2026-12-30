#!/usr/bin/env python3
"""Run a program that is aware of the scale (testdata/native_loader/resolution_client.c) on an X server whose desktop asks for 168 dots per
inch, as a desktop at 175% does.

usage: native-x11-scale.py RAVEN CLIENT WORKDIR MONITORS_TOOL
"""

from pathlib import Path
import os
import subprocess
import sys

from x11_session import X11Session


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    raven, client, work, tool = (Path(argument).resolve() for argument in sys.argv[1:])
    with X11Session(work, (1400, 700)) as session:
        env = os.environ | session.environment() | {"RAVEN_PREFIX": str(work / "prefix")}
        env.pop("WAYLAND_DISPLAY", None)
        # The tool holds a connection until its standard input closes.
        desktop = subprocess.Popen([str(tool), "Xft.antialias:\t1", "Xft.dpi:\t168"], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        try:
            if desktop.stdout.readline().strip() != "ready":
                raise SystemExit("the X server did not take the desktop's resources")
            result = subprocess.run([str(raven), "--run-process", "--execution=native", "--timeout-ms=30000", "--desktop=x11", str(client)],
                                    env=env, capture_output=True, text=True, timeout=45)
        finally:
            desktop.communicate(timeout=10)
    if "Native entry returned 0 " not in result.stdout + result.stderr:
        raise SystemExit(f"the program does not draw at 168 dots per inch: {(result.stdout + result.stderr)[-800:]}")
    print("X11: the program draws at the desktop's 168 dots per inch")


if __name__ == "__main__":
    main()
