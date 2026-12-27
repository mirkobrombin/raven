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


