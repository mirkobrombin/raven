#!/usr/bin/env python3
"""Host bridges (native/nt/bridge.h) end to end, with a synthetic helper. Bridge manifests must belong to root, so the test runs in a user
namespace where the runner is root and /usr/share is an overlay that only this test sees: there it installs the helper and manifests,
some valid, some not. Each width's fixture then checks a prefix that declares nothing, the names a prefix reserves without a route, the
routed ones by every spelling, a run without confinement, children that outlive their launcher, and a server made before the prefix
declared its name. The 64-bit fixture also checks that a start forked ahead by a warm host takes the sandbox.conf of its own launch.

usage: native-bridge.py RAVEN HELPER FIXTURE64 [FIXTURE32]"""

import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

raven, helper, fixtures = sys.argv[1], sys.argv[2], sys.argv[3:]

if os.environ.get("RAVEN_BRIDGE_TEST_INSIDE") != "1":
	bwrap = shutil.which("bwrap")
	sandbox = [bwrap or "bwrap", "--dev-bind", "/", "/", "--unshare-user", "--uid", "0", "--gid", "0", "--overlay-src", "/usr", "--tmp-overlay", "/usr",
		"--overlay-src", "/usr/share", "--tmp-overlay", "/usr/share", "--setenv", "RAVEN_BRIDGE_TEST_INSIDE", "1", "--"]
	if not bwrap or subprocess.run(sandbox + ["true"], capture_output=True).returncode:
		print("SKIP: bwrap cannot make a user namespace with overlays here")
		sys.exit(77)
	os.execv(bwrap, sandbox + [sys.executable, "-I", os.path.abspath(__file__)] + sys.argv[1:])

bridges = "/usr/share/raven/bridges"
installed = f"{bridges}/echo-helper"
os.umask(0o022)
os.makedirs(bridges)
os.makedirs("/usr/share/raven/loose")
os.chmod("/usr/share/raven/loose", 0o777)
for target in (installed, "/usr/share/raven/loose/echo-helper"):
	shutil.copy(helper, target)
	os.chmod(target, 0o755)
manifests = {
	"raven-echo": f"# A synthetic bridge.\nhelper = {installed}\n",
	"raven-alias": f"helper = {installed}\npipe = raven-alias-pipe\n",
	"raven-dup": f"helper = {installed}\nhelper = {installed}\n",
	"raven-relative": "helper = usr/share/raven/bridges/echo-helper\n",
	"raven-unknown": f"helper = {installed}\nmode = fast\n",
	"raven-writable": f"helper = {installed}\n",
	"raven-foreign": "helper = /usr/bin/true\n",
	"raven-loose": "helper = /usr/share/raven/loose/echo-helper\n",
	"raven-mismatch": f"helper = {installed}\npipe = raven-other\n",
	"raven-c1": f"helper = {installed}\npipe = raven-shared\n",
	"raven-c2": f"helper = {installed}\npipe = raven-shared\n",
	"raven-off": f"helper = {installed}\n",
	"raven-twice": f"helper = {installed}\n",
}
for name, text in manifests.items():
	with open(f"{bridges}/{name}.conf", "w") as manifest:
		manifest.write(text)
os.chmod(f"{bridges}/raven-writable.conf", 0o666)
os.symlink("raven-echo.conf", f"{bridges}/raven-link.conf")
declared = ("bridge raven-echo\nbridge raven-alias\traven-alias-pipe\nbridge raven-missing\nbridge raven-dup\nbridge raven-relative\n"
	"bridge raven-unknown\nbridge raven-writable\nbridge raven-link\nbridge raven-foreign\nbridge raven-loose\nbridge raven-mismatch\n"
	"bridge raven-c1\traven-shared\nbridge raven-c2\traven-shared\nbridge-off raven-off\nbridge raven-twice\nbridge raven-twice\traven-twice-b\n"
	"bridge Raven-Upper\n")
unrouted = ["raven-missing", "raven-dup", "raven-relative", "raven-unknown", "raven-writable", "raven-link", "raven-foreign", "raven-loose",
	"raven-mismatch", "raven-shared", "raven-off", "raven-twice", "raven-twice-b"]
started = re.compile(r"start session=([0-9a-f]{32}) fds=0,1,2,3 cwd=/ env=clean")
work = tempfile.mkdtemp(prefix="raven-bridge-")
os.environ["RAVEN_WARM"] = "0"


def fail(text):
	sys.exit(f"FAIL: {text}")


def prefix_of(name, configuration=None):
	prefix = f"{work}/{name}"
	os.makedirs(prefix, exist_ok=True)
	if configuration is not None:
		with open(f"{prefix}/sandbox.conf", "w") as file:
			file.write(configuration)
	return prefix


def run(fixture, prefix, *arguments, environment=None):
	result = subprocess.run([raven, "--run-process", "--execution=native", "--timeout-ms=60000", fixture, "--", *arguments],
		env={**os.environ, "RAVEN_PREFIX": prefix, **(environment or {})}, capture_output=True, text=True, timeout=120)
	found = re.search(r"Native (?:entry returned|process exited with status) (\d+)", result.stdout)
	if not found or found.group(1) != "0":
		fail(f"{os.path.basename(fixture)} {' '.join(arguments)}: {found.group(1) if found else 'no result'}\n{result.stdout}{result.stderr}")


def starts(prefix):
	try:
		with open(f"{prefix}/drive_c/bridge-helper.log") as log:
			lines = log.read().splitlines()
	except FileNotFoundError:
		return []
	for line in lines:
		if not started.fullmatch(line):
			fail(f"a helper started with {line!r}")
	return [started.fullmatch(line).group(1) for line in lines]


def wait_for(condition, seconds=30):
	deadline = time.monotonic() + seconds
	while not condition() and time.monotonic() < deadline:
		time.sleep(0.05)
	return condition()


for fixture in fixtures:
	width = "64" if fixture.endswith("64.exe") else "32"
	# A prefix that declares nothing keeps ordinary pipes, under every name.
	plain = prefix_of(f"plain{width}")
	run(fixture, plain, "ordinary", "raven-echo", "raven-missing")
	if starts(plain):
		fail("a prefix without bridges started a helper")
	# Declared names: refused to servers here, never opened locally, and opened by a helper only when it is valid.
	prefix = prefix_of(f"declared{width}", declared)
	run(fixture, prefix, "reserved", "2", *unrouted)
	run(fixture, prefix, "ordinary", "raven-alias", "raven-upper")
	if starts(prefix):
		fail("a declared name without a route started a helper")
	run(fixture, prefix, "routed", "raven-echo")
	first = starts(prefix)
	run(fixture, prefix, "routed", "raven-alias-pipe")
	second = starts(prefix)[len(first):]
	# 57 opens of the program and one of its child, each with the session of its launch.
	if len(first) != 58 or len(second) != 58 or len(set(first)) != 1 or len(set(second)) != 1 or first[0] == second[0]:
		fail(f"helper starts {len(first)} and {len(second)}, sessions {set(first)} and {set(second)}")
	# Without confinement the names stay reserved and nothing opens them.
	run(fixture, prefix, "reserved", "5", "raven-echo", "raven-alias-pipe", "raven-missing", environment={"RAVEN_NO_CONFINE": "1"})
	if len(starts(prefix)) != 116:
		fail("a run without confinement started a helper")
	# A child and a grandchild open the bridge after the process that started them ended, through the broker of their launch.
	result = f"{prefix}/drive_c/bridge-survive.txt"
	run(fixture, prefix, "survive", "raven-echo", "launcher")
	if not wait_for(lambda: os.path.exists(result) and open(result).read().count("\n") >= 2):
		fail("the child and the grandchild did not report")
	if open(result).read() != "child ok\ngrandchild ok\n" or len(set(starts(prefix)[116:])) != 1 or len(starts(prefix)) != 118:
		fail(f"the surviving processes reported {open(result).read()!r} with {len(starts(prefix)) - 116} helper starts")
	# A server the prefix made before it declared the name gets no client of the bridge's.
	earlier = prefix_of(f"earlier{width}", "")
	server = subprocess.Popen([raven, "--run-process", "--execution=native", "--timeout-ms=90000", "--stdio=inherit", fixture, "--", "serve",
		"raven-echo"], env={**os.environ, "RAVEN_PREFIX": earlier}, stdout=subprocess.PIPE, text=True)
	if server.stdout.readline() != "LISTENING\n":
		fail("the earlier server did not start")
	with open(f"{earlier}/sandbox.conf", "w") as file:
		file.write("bridge raven-echo\n")
	run(fixture, earlier, "routed", "raven-echo")
	open(f"{earlier}/drive_c/bridge-serve-stop", "w").close()
	if server.wait(timeout=60):
		fail(f"the earlier server got a client, or failed: {server.returncode}")
	print(f"PASS: x{width} bridges")

# Starts forked ahead by a warm host take the policy when their request comes, not when they were forked.
fixture = next((fixture for fixture in fixtures if fixture.endswith("64.exe")), None)
if fixture:
	prefix = prefix_of("warm", "")
	environment = {**os.environ, "RAVEN_PREFIX": prefix, "RAVEN_WARM_SECONDS": "30"}
	environment.pop("RAVEN_WARM")

	def start(label, expected, warm):
		launcher = subprocess.Popen([raven, "--run-process", "--execution=native", "--stdio=inherit", fixture, "--", "warm", "raven-echo"],
			env=environment, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
		pipe = os.readlink(f"/proc/{launcher.pid}/fd/0")
		if launcher.stdout.readline() != b"READY\n":
			fail(f"{label}: the program did not start")
		if warm:
			# The start runs in a fork of the warm host, not under the raven command, when the processes holding its input do not
			# descend from that command.
			def parent(process):
				with open(f"/proc/{process}/stat") as stat:
					return int(stat.read().rsplit(")", 1)[1].split()[1])

			def descends(process):
				while process > 1:
					if process == launcher.pid:
						return True
					process = parent(process)
				return False

			holders = []
			for entry in filter(str.isdigit, os.listdir("/proc")):
				try:
					if os.readlink(f"/proc/{entry}/fd/0") == pipe and not descends(int(entry)):
						holders.append(entry)
				except OSError:
					pass
			if not holders:
				fail(f"{label}: the start did not run on a warm host")
		launcher.stdin.write(b"go\n")
		launcher.stdin.close()
		output = launcher.stdout.read()
		if launcher.wait(timeout=60) or output != expected:
			fail(f"{label}: {output!r}, status {launcher.returncode}")

	start("first", b"ORDINARY\n", False)
	start("second", b"ORDINARY\n", False)
	time.sleep(1)
	with open(f"{prefix}/sandbox.conf", "w") as file:
		file.write("bridge raven-echo\n")
	start("declared", b"ROUTED\n", True)
	with open(f"{prefix}/sandbox.conf", "w") as file:
		file.write("")
	start("taken back", b"ORDINARY\n", True)
	if len(starts(prefix)) != 1:
		fail(f"the warm starts started {len(starts(prefix))} helpers, not one")
	marker = f"RAVEN_PREFIX={prefix}".encode()
	for entry in filter(str.isdigit, os.listdir("/proc")):
		try:
			if marker in open(f"/proc/{entry}/environ", "rb").read().split(b"\0"):
				os.kill(int(entry), signal.SIGKILL)
		except OSError:
			pass
	print("PASS: warm starts take their own launch's bridges")
shutil.rmtree(work, ignore_errors=True)
print("PASS: host bridges")
