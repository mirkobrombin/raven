"""The runtimes scripts/benchmark-suite.py compares: how each starts a program, keeps its prefix and ends."""

import os
from pathlib import Path
import shutil
import signal
import subprocess
import time

import labwc_session
from lavapipe import icd as lavapipe_icd

DIRECT3D = "d3d9,d3d11,dxgi,d3d10core,d3d12,d3d12core=n"


def processes_with(marker):
    """The processes that carry `marker` in their environment."""
    found = []
    for entry in Path("/proc").iterdir():
        try:
            if entry.name.isdigit() and marker.encode() in (entry / "environ").read_bytes().split(b"\0"):
                found.append(int(entry.name))
        except OSError:
            continue
    return found


def holds_ntsync(pid):
    try:
        return any(os.readlink(link) == "/dev/ntsync" for link in Path(f"/proc/{pid}/fd").iterdir())
    except OSError:
        return False


class Runtime:
    """`program` is Raven's launcher, or bin/wine of a Wine or a Soda. A fresh prefix is a copy of one initialised beforehand."""

    def __init__(self, name, program, work):
        self.name, self.program, self.raven = name, program, name == "raven"
        self.server = program.with_name("wineserver")
        self.warm = work / f"{name}-warm"
        self.version, self.ntsync = "", False
        self.marker = f"RAVEN_BENCH_RUN={name}-{os.getpid()}"

    def environment(self, prefix, direct3d=False):
        env = {"PATH": "/usr/bin:/bin", "HOME": os.environ["HOME"], "TMPDIR": os.environ.get("TMPDIR", "/tmp"), "LANG": "C.UTF-8",
               "VK_DRIVER_FILES": str(lavapipe_icd()), "LP_NUM_THREADS": "2"} | labwc_session.environment(False)
        env |= dict([self.marker.split("=", 1)])
        if self.raven:
            return env | {"RAVEN_PREFIX": str(prefix)}
        overrides = "mscoree=;mshtml=;winemenubuilder.exe=d" + (";" + DIRECT3D if direct3d else "")
        return env | {"WINEPREFIX": str(prefix), "WINEDEBUG": "-all", "WINEDLLOVERRIDES": overrides}

    def command(self, program, arguments=(), desktop=False, directory=None):
        if not self.raven:
            return [str(self.program), str(program), *arguments]
        command = [str(self.program), "--run-process", "--execution=native", "--stdio=inherit", "--timeout-ms=600000"]
        command += ["--desktop=wayland"] if desktop else []
        # A program finds its files in its working directory; drive Z is the host's root.
        command += ["--directory=Z:" + str(directory).replace("/", "\\")] if directory else []
        return command + [str(program)] + (["--", *arguments] if arguments else [])

    def system_program(self, name):
        return self.program.with_name(name + ".exe") if self.raven else name

    def ending(self):
        """The command that ends the processes the runtime left behind, if it leaves any."""
        return [] if self.raven else [str(self.server), "-k"]

    def prepare(self, startup):
        """Initialises the prefix every trial gets a copy of."""
        env = self.environment(self.warm)
        quiet = {"stdout": subprocess.DEVNULL, "stderr": subprocess.DEVNULL}
        if self.raven:
            said = subprocess.run(self.command(startup), env=env | {"RAVEN_TRACE_WAITS": "1"}, capture_output=True, text=True, timeout=600, check=True)
            self.ntsync = "kernel objects through /dev/ntsync" in said.stdout + said.stderr
        else:
            subprocess.run(self.command(startup), env=env, **quiet, timeout=600, check=True)
            # The server stays for some seconds after the last program and holds the device when it keeps the kernel's objects.
            self.ntsync = any(holds_ntsync(pid) for pid in processes_with(self.marker))
            self.version = subprocess.run([str(self.program), "--version"], env=env, capture_output=True, text=True, timeout=60, check=True).stdout.strip()
            subprocess.run([str(self.program), "reg", "add", "HKCU\\Software\\Wine\\Drivers", "/v", "Graphics", "/d", "wayland", "/f"], env=env,
                           **quiet, timeout=120, check=True)
            subprocess.run([str(self.server), "-w"], env=env, timeout=120, check=True)

    def fresh(self, prefix):
        shutil.copytree(self.warm, prefix, symlinks=True)

    def finish(self, prefix):
        if not self.raven:
            subprocess.run(self.ending(), env=self.environment(prefix), capture_output=True, timeout=60, check=False)
        for _ in range(20):
            left = processes_with(self.marker)
            if not left:
                return
            for pid in left:
                try:
                    os.kill(pid, signal.SIGKILL)
                except OSError:
                    pass
            time.sleep(0.1)
