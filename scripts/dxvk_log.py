"""The errors DXVK logged while a test ran, shown when the test fails.

DXVK writes one log per module (msaa_d3d11.log, msaa_dxgi.log) into the program's current directory, which is inside the test's work
directory and stays on the machine that ran it. A failure that only happens elsewhere, such as a lost device or a fence that could not be
waited for, is then explained in the test's own output.
"""

from contextlib import contextmanager
from pathlib import Path
import sys


def errors(work, limit=20):
    """The err: lines of every DXVK log under work, the last ones first cut when there are more than limit."""
    found = []
    for log in sorted(Path(work).rglob("*.log")):
        if not log.stem.endswith(("_d3d11", "_dxgi", "_d3d10core", "_d3d9")):
            continue
        for line in log.read_text(errors="replace").splitlines():
            if line.startswith("err:"):
                found.append(f"{log.name}: {line}")
    return found[:limit]


@contextmanager
def shown_on_failure(work):
    """Prints the DXVK errors under work to stderr when the block exits with a failure."""
    try:
        yield
    except BaseException as failure:
        if not (isinstance(failure, SystemExit) and failure.code in (None, 0)):
            for line in errors(work):
                print(line, file=sys.stderr)
        raise
