#!/usr/bin/env python3
"""Compare how fast Raven and Wine render frames from the same program on the same compositor and Vulkan driver.

Workloads, each timing its own frames with the performance counter after a warm-up and writing the count and the microseconds they took:
  present_rate  testdata/d3d11/present_rate.exe presents a triangle 2000 times at 256 by 256 without waiting for the display: the
                presentation path alone (DXVK, the Vulkan driver and the compositor)
  game_load     testdata/d3d11/game_load.exe, a Direct3D 11 frame shaped like a game's: six worker threads woken and waited for
                with semaphores, the keyboard polled, 400 textured draws each with its own constant buffer and viewport, 600 frames
                at 1280 by 720
  game_load12   testdata/d3d12/game_load12.exe, the same frame in Direct3D 12 through vkd3d-proton: six threads record 480 draws
                into command lists of their own, the render thread executes them, presents and waits for a fence

Both runtimes load the same DXVK and vkd3d-proton DLLs from the program's directory. The runtimes alternate trial by trial, Raven first
on even trials and Wine first on odd ones, so a change in the machine's load weighs on both; every trial starts from a fresh prefix on
its own isolated headless compositor. The table shows the median frame rate with the slowest and fastest trial, and samples.json in
WORKDIR keeps every trial. By default Vulkan is Mesa's lavapipe, which gives the same figures on any machine; --gpu uses the host's
driver instead.

usage: benchmark-frames.py RAVEN WINE TESTDATA DXVK_PE64_DIRECTORY WORKDIR [REPEATS] [--vkd3d VKD3D_PE64_DIRECTORY] [--gpu]
                           [--workload NAME]...
"""

from pathlib import Path
import argparse
import hashlib
import json
import os
import shutil
import statistics
import subprocess
import time
from lavapipe import icd as lavapipe_icd

# Workload: program, the file it writes in C:\, and whether it needs vkd3d-proton.
WORKLOADS = {
    "present_rate": ("d3d11/present_rate.exe", "present_rate.txt", False),
    "game_load": ("d3d11/game_load.exe", "game_load.txt", False),
    "game_load12": ("d3d12/game_load12.exe", "game_load12.txt", True),
}


def wineserver(wine):
    return next((path for path in (wine.with_name("wineserver"), Path("/usr/lib/x86_64-linux-gnu/wine/wineserver"), Path("/usr/lib/wine/wineserver"))
                 if path.exists()), wine.with_name("wineserver"))


def run_once(runtime, raven, wine, program, marker_name, prefix, work, gpu):
    """One trial: the frame count divided by the seconds the program timed, or None when it did not write a result."""
    runtime_dir = Path(f"/run/user/{os.getuid()}/raven-labwc-bench")
    runtime_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
    for name in ("wayland-0", "wayland-0.lock"):
        (runtime_dir / name).unlink(missing_ok=True)
    env = {"PATH": "/usr/bin:/bin", "HOME": os.environ["HOME"], "TMPDIR": os.environ.get("TMPDIR", str(work)), "XDG_RUNTIME_DIR": str(runtime_dir),
           "WAYLAND_DISPLAY": "wayland-0"}
    if not gpu:
        env |= {"VK_DRIVER_FILES": str(lavapipe_icd()), "LP_NUM_THREADS": "2"}
    compositor = subprocess.Popen(["labwc"], env=env | {"WLR_BACKENDS": "headless", "WLR_RENDERER": "pixman", "WLR_HEADLESS_OUTPUTS": "1"},
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(100):
            if (runtime_dir / "wayland-0").exists():
                break
            time.sleep(0.1)
        time.sleep(0.5)
        if runtime == "raven":
            env["RAVEN_PREFIX"] = str(prefix)
            command = [str(raven), "--run-process", "--execution=native", "--timeout-ms=300000", "--desktop=wayland", str(program)]
        else:
            env |= {"WINEPREFIX": str(prefix), "WINEDEBUG": "-all", "WINEDLLOVERRIDES": "mscoree=;mshtml=;d3d11,dxgi,d3d10core,d3d12,d3d12core=n"}
            command = [str(wine), str(program)]
        marker = prefix / "drive_c" / marker_name
        marker.unlink(missing_ok=True)
        process = subprocess.Popen(command, env=env, cwd=program.parent, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.time() + float(os.environ.get("RAVEN_BENCH_TIMEOUT", "300"))
            while time.time() < deadline and process.poll() is None and not marker.exists():
                time.sleep(0.05)
            time.sleep(0.2)
            fields = marker.read_text().split() if marker.exists() else []
            if len(fields) < 2 or not fields[0].isdigit() or not fields[1].isdigit() or not int(fields[1]):
                return None
            return int(fields[0]) / (int(fields[1]) / 1e6)
        finally:
            process.terminate()
            try:
                process.wait(10)
            except subprocess.TimeoutExpired:
                process.kill()
            if runtime == "wine":
                subprocess.run([str(wineserver(wine)), "-k"], env=env, capture_output=True, timeout=60)
    finally:
        compositor.terminate()
        compositor.wait(10)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description="Compare Raven and Wine frame rates on the same programs.")
    for name in ("raven", "wine", "testdata", "dxvk", "work"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    parser.add_argument("repeats", type=int, nargs="?", default=3)
    parser.add_argument("--vkd3d", type=lambda value: Path(value).resolve(), help="vkd3d-proton's PE64 directory, for game_load12")
    parser.add_argument("--gpu", action="store_true", help="use the host's Vulkan driver instead of lavapipe")
    parser.add_argument("--workload", action="append", choices=sorted(WORKLOADS), help="run only these workloads (repeatable)")
    args = parser.parse_args()
    selected = args.workload or ["present_rate"]
    if any(WORKLOADS[name][2] for name in selected) and not args.vkd3d:
        parser.error("game_load12 needs --vkd3d")
    shutil.rmtree(args.work, ignore_errors=True)
    args.work.mkdir(parents=True)
    program_dir = args.work / "program"
    program_dir.mkdir()
    for name in ("d3d11.dll", "dxgi.dll", "d3d10core.dll"):
        shutil.copy(args.dxvk / name, program_dir / name)
    if args.vkd3d:
        for name in ("d3d12.dll", "d3d12core.dll"):
            shutil.copy(args.vkd3d / name, program_dir / name)
    for name in selected:
        shutil.copy(args.testdata / WORKLOADS[name][0], program_dir / Path(WORKLOADS[name][0]).name)
    # Wine is measured on a prefix wineboot initialised beforehand, so no trial pays for that.
    warm = args.work / "wine-warm"
    warm_env = {"PATH": "/usr/bin:/bin", "HOME": os.environ["HOME"], "WINEPREFIX": str(warm), "WINEDEBUG": "-all"}
    subprocess.run([str(args.wine), "wineboot", "-u"], env=warm_env, capture_output=True, timeout=300)
    subprocess.run([str(wineserver(args.wine)), "-k"], env=warm_env, capture_output=True, timeout=60)
    measurements = []
    rates = {name: {"raven": [], "wine": []} for name in selected}
    for name in selected:
        program = program_dir / Path(WORKLOADS[name][0]).name
        for trial in range(args.repeats):
            for runtime in ("raven", "wine") if trial % 2 == 0 else ("wine", "raven"):
                prefix = args.work / f"prefix-{name}-{runtime}-{trial}"
                if runtime == "wine":
                    shutil.copytree(warm, prefix, symlinks=True)
                rate = run_once(runtime, args.raven, args.wine, program, WORKLOADS[name][1], prefix, args.work, args.gpu)
                shutil.rmtree(prefix, ignore_errors=True)
                measurements.append(dict(workload=name, runtime=runtime, trial=trial + 1, frames_per_second=rate))
                if rate:
                    rates[name][runtime].append(rate)
    summary = {"vulkan": "host driver" if args.gpu else "lavapipe", "raven_sha256": digest(args.raven),
               "dlls": {path.name: digest(path) for path in sorted(program_dir.glob("*.dll"))}, "trials": measurements}
    (args.work / "samples.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(f"Vulkan: {summary['vulkan']}")
    print(f"{'workload':13} {'runtime':8} {'median fps':>11} {'slowest':>9} {'fastest':>9}  runs")
    for name in selected:
        for runtime, values in rates[name].items():
            if values:
                print(f"{name:13} {runtime:8} {statistics.median(values):11.1f} {min(values):9.1f} {max(values):9.1f}  {len(values)}/{args.repeats}")
            else:
                print(f"{name:13} {runtime:8} {'-':>11} {'-':>9} {'-':>9}  0/{args.repeats}")


if __name__ == "__main__":
    main()
