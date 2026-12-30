#!/usr/bin/env python3
"""Check text composed by the input method of a Wayland desktop.

raven-virtual-input-method composes and settles texts on an isolated compositor while testdata/native_loader/input_method_client.c, whose
exit code is the line of its first check that failed, looks at what reaches its windows.

usage: native-input-method.py RAVEN CLIENT INPUT_METHOD WORKDIR [STEP...]
"""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import time

STEPS = ["on", "compose=3:3:に", "compose=0:6:日本", "settle=日本語", "on", "compose=3:3:か", "settle=漢字", "off", "on", "compose=1:1:x",
         "on", "compose=1:1:y", "on", "settle=end"]


def main():
    raven, client, method, work = (Path(argument).resolve() for argument in sys.argv[1:5])
    work.mkdir(parents=True, exist_ok=True)
    runtime = Path(tempfile.mkdtemp(prefix="wl-", dir=os.environ.get("TMPDIR", str(work))))
    env = os.environ | {"XDG_RUNTIME_DIR": str(runtime), "WAYLAND_DISPLAY": "wayland-0", "WLR_BACKENDS": "headless",
                        "WLR_RENDERER": "pixman", "WLR_HEADLESS_OUTPUTS": "1", "RAVEN_PREFIX": str(work / "prefix"),
                        "RAVEN_TRACE_ACTIVATION": "1"}
    for key in ("MANGOHUD", "LD_PRELOAD"):
        env.pop(key, None)
    processes = []
    try:
        with (work / "compositor.log").open("wb") as compositor_log, (work / "guest.log").open("wb") as guest_log, \
                (work / "method.log").open("wb") as method_log:
            compositor = subprocess.Popen(["labwc"], env=env, stdout=compositor_log, stderr=compositor_log)
            processes.append(compositor)
            deadline = time.monotonic() + 10
            while not (runtime / "wayland-0").exists():
                if compositor.poll() is not None or time.monotonic() > deadline:
                    raise RuntimeError("isolated compositor did not start")
                time.sleep(0.05)
            time.sleep(0.5)
            typing = subprocess.Popen([str(method), *(sys.argv[5:] or STEPS)], env=env, stdout=method_log, stderr=method_log)
            processes.append(typing)
            guest = subprocess.Popen([str(raven), "--run-process", "--execution=native", "--timeout-ms=45000", "--desktop=wayland", str(client)],
                                     env=env, stdout=guest_log, stderr=guest_log)
            processes.append(guest)
            status = guest.wait(timeout=50)
        if status:
            for name in ("method.log", "guest.log"):
                print(f"--- {name}\n" + (work / name).read_text(errors="replace")[-6000:])
            raise RuntimeError(f"the check at line {status} of the client failed")
        print("Composed text reached the program")
    finally:
        for process in reversed(processes):
            if process.poll() is None:
                process.kill()
                process.wait(timeout=10)
        shutil.rmtree(runtime)


if __name__ == "__main__":
    main()
