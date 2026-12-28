#!/usr/bin/env python3
"""Runs a program that starts others, and looks at the one that waits: it must be a process forked from the host the first start left
prepared, with the arguments of its own program on its command line. No process of the runtime may be left once the program ended."""

import os
import subprocess
import sys
import tempfile
import time

raven, program = sys.argv[1], sys.argv[2]


def command_line(process):
	try:
		with open(f"/proc/{process}/cmdline", "rb") as line:
			return line.read().rstrip(b"\0").split(b"\0")
	except OSError:
		return []


def running(mark):
	"""The processes of the runtime started with this prefix in their environment."""
	found = []
	for entry in os.listdir("/proc"):
		if entry.isdigit() and int(entry) != os.getpid():
			try:
				with open(f"/proc/{entry}/environ", "rb") as environment:
					if mark in environment.read() and b"raven" in command_line(entry)[0]:
						found.append(int(entry))
			except (OSError, IndexError):
				pass
	return found


with tempfile.TemporaryDirectory() as prefix:
	environment = dict(os.environ, RAVEN_PREFIX=prefix, RAVEN_WARM_SECONDS="1")
	environment.pop("RAVEN_WARM", None)
	start = subprocess.Popen([raven, "--run-process", "--execution=native", "--timeout-ms=100000", "--stdio=inherit", program], env=environment,
		stdin=subprocess.PIPE, stdout=subprocess.PIPE)
	said = start.stdout.readline()
	if said != b"HOLD\n":
		sys.exit(f"the program did not reach its last start: {said!r}")
	processes = running(prefix.encode())
	forked = []
	for process in processes:
		with open(f"/proc/{process}/stat") as stat:
			parent = int(stat.read().rsplit(")", 1)[1].split()[1])
		line = command_line(process)
		if b"--prepared-host" in command_line(parent) and line[-1].endswith(os.path.basename(program).encode()):
			forked.append(process)
	if len(forked) != 1 and len(os.sched_getaffinity(0)) > 1:
		sys.exit(f"{len(forked)} starts run on the prepared host, not one: {[command_line(process)[1:4] for process in processes]}")
	start.stdin.write(b"\n")
	start.stdin.close()
	said = start.stdout.read()
	if said != b"PASS\n" or start.wait(timeout=60) != 0:
		sys.exit(f"the program said {said!r}, status {start.returncode}")
	# A warm host may stay for the next start of the program itself; the prepared one ends with the programs it served.
	for _ in range(50):
		left = [process for process in running(prefix.encode()) if b"--prepared-host" in command_line(process)]
		if not left:
			break
		time.sleep(0.1)
	else:
		sys.exit(f"the prepared host is still there: {left}")
print("PASS: programs start on the prepared host")
