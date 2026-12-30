import importlib.util, os, subprocess, sys, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import labwc_session
raven, installer, evidence = map(Path, sys.argv[1:4])
evidence.mkdir(parents=True, exist_ok=True)
env = labwc_session.environment(False)
def tool(*a):
    return subprocess.run(a, env=env, capture_output=True, text=True, timeout=20)
with (evidence / "labwc.log").open("wb") as log, (evidence / "setup.txt").open("wb") as out:
    compositor = labwc_session.start(log, False)
    more = {"RAVEN_PREFIX": "/opt/ci/net-prefix", "RAVEN_TRACE_FAIL": "1", "RAVEN_TRACE_EXCEPTIONS": "1", "RAVEN_TRACE_API_ON": "/opt/ci/trace-on", "RAVEN_TRACE_STRINGS": "1"}
    p = subprocess.Popen([str(raven), "--run-process", "--execution=native", "--timeout-ms=600000", "--desktop=wayland", str(installer)],
                         env=env | more, stdout=out, stderr=out)
    begun = time.monotonic(); seen = ""; number = 0; since = None
    while p.poll() is None and time.monotonic() - begun < 420:
        time.sleep(3)
        if time.monotonic() - begun > 20:
            Path("/opt/ci/trace-on").touch()
        titles = tool("wlrctl", "toplevel", "list").stdout
        number += 1
        if titles != seen or number % 10 == 0:
            print(f"{time.monotonic() - begun:.0f}s {titles!r}", flush=True)
            tool("grim", str(evidence / f"{number:03}.png"))
        if titles != seen:
            seen = titles; since = time.monotonic()
        if since and "4.8.1" in titles and time.monotonic() - since > 45:
            tool("grim", str(evidence / "settled.png")); break
        if "Dialog" in titles and time.monotonic() - since > 25:
            out.flush(); print("click at", (evidence / "setup.txt").stat().st_size, flush=True)
            for a in (("move", "-4000", "-4000"), ("move", "748", "570"), ("click",)):
                tool("wlrctl", "pointer", *a); time.sleep(0.5)
            time.sleep(4); tool("grim", str(evidence / "clicked.png")); time.sleep(4); tool("grim", str(evidence / "later.png")); break
    print("status", p.poll(), flush=True)
    p.terminate()
