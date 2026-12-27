#!/usr/bin/env python3
"""Host bridges (brokered_bridge in native/nt/confine.h) end to end, with a synthetic helper. Bridge manifests must belong to root. The test
runs in a user namespace where the runner is root and /usr/share/raven is a folder that only this test sees. On a CI runner that is root
already, in a container that is thrown away, it installs them directly.

usage: native-bridge.py RAVEN HELPER FIXTURE64 [FIXTURE32]"""

import atexit
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

raven, helper, fixtures = sys.argv[1], sys.argv[2], sys.argv[3:]

if "RAVEN_BRIDGE_TEST_INSIDE" not in os.environ and not (os.environ.get("GITHUB_ACTIONS") == "true" and os.geteuid() == 0):
	bwrap = shutil.which("bwrap")
	sandbox = [bwrap or "bwrap", "--dev-bind", "/", "/", "--unshare-user", "--uid", "0", "--gid", "0", "--overlay-src", "/usr", "--tmp-overlay", "/usr",
		"--overlay-src", "/usr/share", "--tmp-overlay", "/usr/share", "--tmpfs", "/usr/share/raven", "--setenv", "RAVEN_BRIDGE_TEST_INSIDE", "1", "--"]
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
shutil.copy(helper, f"{bridges}/plain-file")
os.chmod(f"{bridges}/plain-file", 0o644)
os.symlink("echo-helper", f"{bridges}/link-helper")
# A program that is wrong only by its owner. In the user namespace the files of the system belong to nobody.
foreign = os.path.realpath("/usr/bin/true")
if os.stat(foreign).st_uid == 0:
	foreign = shutil.copy(helper, f"{bridges}/foreign-helper")
	os.chown(foreign, 1, 1)
manifests = {
	"raven-echo": f"# A synthetic bridge.\nhelper = {installed}\n",
	"raven-relative": "helper = usr/share/raven/bridges/echo-helper\n",
	"raven-empty": "",
	"raven-writable": f"helper = {installed}\n",
	"raven-loose": "helper = /usr/share/raven/loose/echo-helper\n",
	"raven-linked": f"helper = {bridges}/link-helper\n",
	"raven-plain": f"helper = {bridges}/plain-file\n",
	"raven-foreign": f"helper = {foreign}\n",
}
for name, text in manifests.items():
	with open(f"{bridges}/{name}.conf", "w") as manifest:
		manifest.write(text)
os.chmod(f"{bridges}/raven-writable.conf", 0o666)
os.symlink("raven-echo.conf", f"{bridges}/raven-link.conf")
# The declared names without a permitted helper, and the file that is refused for each.
unserved = {
	"raven-missing": f"{bridges}/raven-missing.conf",
	"raven-relative": "usr/share/raven/bridges/echo-helper",
	"raven-empty": f"{bridges}/raven-empty.conf",
	"raven-writable": f"{bridges}/raven-writable.conf",
	"raven-loose": "/usr/share/raven/loose/echo-helper",
	"raven-linked": f"{bridges}/link-helper",
	"raven-plain": f"{bridges}/plain-file",
	"raven-foreign": foreign,
	"raven-link": f"{bridges}/raven-link.conf",
}
declared = "".join(f"bridge {name}\n" for name in ["raven-echo", *unserved])
work = tempfile.mkdtemp(prefix="raven-bridge-")
atexit.register(shutil.rmtree, work, ignore_errors=True)
os.environ["RAVEN_WARM"] = "0"


def fail(text):
	sys.exit(f"FAIL: {text}")


def prefix_of(name, configuration):
	prefix = f"{work}/{name}"
	os.makedirs(prefix)
	configure(prefix, configuration)
	return prefix


def configure(prefix, configuration):
	with open(f"{prefix}/sandbox.conf", "w") as file:
		file.write(configuration)


def run(fixture, prefix, *arguments, environment=None):
	result = subprocess.run([raven, "--run-process", "--execution=native", "--timeout-ms=60000", fixture, "--", *arguments],
		env={**os.environ, "RAVEN_PREFIX": prefix, **(environment or {})}, capture_output=True, text=True, timeout=120)
	found = re.search(r"Native (?:entry returned|process exited with status) (\d+)", result.stdout)
	if not found or found.group(1) != "0":
		fail(f"{os.path.basename(fixture)} {' '.join(arguments)}: {found.group(1) if found else 'no result'}\n{result.stdout}{result.stderr}")
	return result.stderr


def starts(prefix):
	try:
		with open(f"{prefix}/drive_c/bridge-helper.log") as log:
			lines = log.read().splitlines()
	except FileNotFoundError:
		return 0
	if set(lines) != {"start 0 1 2 3"}:
		fail(f"helpers started with {set(lines)}")
	return len(lines)


def wait_for(condition, seconds=30):
	deadline = time.monotonic() + seconds
	while not condition() and time.monotonic() < deadline:
		time.sleep(0.05)
	return condition()


for fixture in fixtures:
	width = "64" if fixture.endswith("64.exe") else "32"
	# A prefix that declares nothing keeps ordinary pipes, also under a name with a manifest.
	run(fixture, prefix_of(f"plain{width}", ""), "ordinary", "raven-echo", "raven-missing")
	# Declared names without a helper that root alone can change. sandbox.log notes the file that is refused.
	prefix = prefix_of(f"declared{width}", declared)
	run(fixture, prefix, "reserved", "2", *unserved)
	with open(f"{prefix}/sandbox.log") as log:
		refused = {line.split("\tbridge\t")[1] for line in log.read().splitlines() if "\tbridge\t" in line}
	if refused != set(unserved.values()):
		fail(f"sandbox.log notes {refused}")
	if starts(prefix):
		fail("a declared name without a helper started one")
	# 28 opens: 27 of the program and one of its child.
	told = run(fixture, prefix, "routed", "raven-echo")
	if not wait_for(lambda: starts(prefix) >= 28) or "echo helper\n" not in told:
		fail(f"{starts(prefix)} helper starts, error output {told!r}")
	# Without confinement the names stay reserved and nothing opens them.
	run(fixture, prefix, "reserved", "5", "raven-echo", "raven-missing", environment={"RAVEN_NO_CONFINE": "1"})
	# A child and a grandchild open the bridge after the process that started them ended.
	result = f"{prefix}/drive_c/bridge-survive.txt"
	run(fixture, prefix, "survive", "raven-echo", "launcher")
	if not wait_for(lambda: os.path.exists(result) and open(result).read().count("\n") >= 2) or open(result).read() != "child ok\ngrandchild ok\n":
		fail("the child or the grandchild did not open the bridge")
	if starts(prefix) != 30:
		fail(f"{starts(prefix)} helper starts, not 30")
	# A server that was there before the prefix declared its name gets no client, not even when the bridge has no helper.
	earlier = prefix_of(f"earlier{width}", "")
	server = subprocess.Popen([raven, "--run-process", "--execution=native", "--timeout-ms=90000", "--stdio=inherit", fixture, "--", "serve",
		"raven-missing"], env={**os.environ, "RAVEN_PREFIX": earlier}, stdout=subprocess.PIPE, text=True)
	if server.stdout.readline() != "LISTENING\n":
		fail("the earlier server did not start")
	configure(earlier, "bridge raven-missing\n")
	run(fixture, earlier, "reserved", "2", "raven-missing")
	open(f"{earlier}/drive_c/bridge-serve-stop", "w").close()
	if server.wait(timeout=60):
		fail(f"the earlier server got a client, or failed: {server.returncode}")
	print(f"PASS: x{width} bridges")

# A start that a warm host forked ahead has the sandbox.conf and the error output of the run that takes it.
fixture = next((fixture for fixture in fixtures if fixture.endswith("64.exe")), None)
if fixture:
	prefix = prefix_of("warm", "")
	# A start made ahead is given up when the program's folder changes, so the program has one that no other test writes to.
	alone = os.path.join(work, "alone")
	os.mkdir(alone)
	fixture = shutil.copy(fixture, alone)
	environment = {**os.environ, "RAVEN_PREFIX": prefix, "RAVEN_WARM_SECONDS": "30"}
	environment.pop("RAVEN_WARM")

	def processes():
		"""The processes of the prefix. Between two runs they are the warm host and the start it forked ahead."""
		found = []
		for entry in filter(str.isdigit, os.listdir("/proc")):
			try:
				if f"RAVEN_PREFIX={prefix}".encode() in open(f"/proc/{entry}/environ", "rb").read().split(b"\0"):
					found.append(int(entry))
			except OSError:
				pass
		return found

	def input_of(process):
		try:
			return os.readlink(f"/proc/{process}/fd/0")
		except OSError:
			return None

	def waiting():
		# The host, the start it forked ahead, that start's broker and their two guest processes.
		wait_for(lambda: len(processes()) >= 5)
		return processes()

	def start(expected, before=None):
		launcher = subprocess.Popen([raven, "--run-process", "--execution=native", "--stdio=inherit", fixture, "--", "warm", "raven-echo", "raven-missing"],
			env=environment, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
		if launcher.stdout.readline() != "READY\n":
			fail("the program of a warm start did not start")
		if before and input_of(launcher.pid) not in map(input_of, before):
			now = {process: input_of(process) for process in processes()}
			fail(f"no start that waited took the run: its input is {input_of(launcher.pid)}, {before} waited, the prefix now has {now}")
		output, errors = launcher.communicate("go\n", timeout=60)
		if launcher.returncode or output != expected:
			fail(f"warm start: {output!r}, status {launcher.returncode}\n{errors}")
		return errors

	start("ORDINARY\nORDINARY\n")
	start("ORDINARY\nORDINARY\n")
	before = waiting()
	configure(prefix, "bridge raven-echo\nbridge raven-missing\n")
	errors = start("SERVED\nRESERVED\n", before)
	if "echo helper\n" not in errors:
		fail(f"the error output of a warm start: {errors!r}")
	before = waiting()
	configure(prefix, "")
	start("ORDINARY\nORDINARY\n", before)
	for process in processes():
		os.kill(process, signal.SIGKILL)
	print("PASS: warm starts have the bridges of their own run")
print("PASS: host bridges")
