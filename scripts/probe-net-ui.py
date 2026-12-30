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
    more = {"RAVEN_PREFIX": "/opt/ci/net-prefix", "RAVEN_TRACE_FAIL": "1", "RAVEN_TRACE_EXCEPTIONS": "1"}
    p = subprocess.Popen([str(raven), "--run-process", "--execution=native", "--timeout-ms=2300000", "--desktop=wayland", str(installer)],
                         env=env | more, stdout=out, stderr=out)
    begun = time.monotonic(); steps = ["settled"]; seen = ""
    def click(x, y):
        for a in (("move", "-4000", "-4000"), ("move", str(x), str(y)), ("click",)):
            tool("wlrctl", "pointer", *a); time.sleep(0.5)
    while p.poll() is None and time.monotonic() - begun < 2200:
        time.sleep(3)
        titles = tool("wlrctl", "toplevel", "list").stdout
        now = int(time.monotonic() - begun)
        if titles != seen:
            print(f"{now}s {titles!r}", flush=True); seen = titles
            tool("grim", str(evidence / f"{now:04}.png"))
        elif now % 60 < 3:
            tool("grim", str(evidence / f"{now:04}.png"))
        if steps and "Microsoft .NET" in titles:
            steps.clear(); time.sleep(5); tool("grim", str(evidence / "a-licence.png"))
            click(440, 488); time.sleep(1); tool("grim", str(evidence / "b-accepted.png"))
            click(760, 555); time.sleep(8); tool("grim", str(evidence / "c-installing.png"))
        if not steps and list(Path("/opt/ci/net-prefix/drive_c/windows/Microsoft.NET").glob("Framework64/v4.0.30319/clr.dll")) and "done" not in globals():
            globals()["done"] = now; print("clr.dll at", now, flush=True)
        if "done" in globals() and now - globals()["done"] > 400:
            break
    tool("grim", str(evidence / "z-last.png"))
    print("status", p.poll(), flush=True)
    p.terminate()
