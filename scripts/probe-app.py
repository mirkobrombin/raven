"""probe-app.py RAVEN PREFIX EVIDENCE SECONDS PROGRAM [CLICK...]: runs a program on a headless desktop and keeps pictures of its windows.
A CLICK is SECOND:X:Y."""
import os, subprocess, sys, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import labwc_session
raven, prefix, evidence, seconds, program = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
clicks = [tuple(map(int, item.split(":"))) for item in sys.argv[6:]]
evidence.mkdir(parents=True, exist_ok=True)
env = labwc_session.environment(False)
def tool(*a):
    return subprocess.run(a, env=env, capture_output=True, text=True, timeout=20)
with (evidence / "labwc.log").open("ab") as log, (evidence / "out.txt").open("wb") as out:
    labwc_session.start(log, False)
    more = {"RAVEN_PREFIX": prefix, "RAVEN_TRACE_FAIL": "1", "RAVEN_TRACE_EXCEPTIONS": "1"}
    more |= {name: value for name, value in os.environ.items() if name.startswith("RAVEN_") and name != "RAVEN_PREFIX"}
    p = subprocess.Popen([str(raven), "--run-process", "--execution=native", f"--timeout-ms={seconds * 1000 + 60000}", "--desktop=wayland", program],
                         env=env | more, stdout=out, stderr=out)
    begun = time.monotonic(); seen = None; last = -100
    while p.poll() is None and time.monotonic() - begun < seconds:
        time.sleep(2)
        now = int(time.monotonic() - begun)
        while clicks and clicks[0][0] <= now:
            _, x, y = clicks.pop(0)
            for a in (("move", "-4000", "-4000"), ("move", str(x), str(y)), ("click",)):
                tool("wlrctl", "pointer", *a); time.sleep(0.5)
        titles = tool("wlrctl", "toplevel", "list").stdout
        if titles != seen or now - last >= 30:
            if titles != seen:
                print(f"{now}s {titles!r}", flush=True)
            seen, last = titles, now
            tool("grim", str(evidence / f"{now:04}.png"))
    tool("grim", str(evidence / "last.png"))
    print("status", p.poll(), "after", int(time.monotonic() - begun), flush=True)
    if p.poll() is None:
        p.terminate()
