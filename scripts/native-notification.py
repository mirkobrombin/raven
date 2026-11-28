#!/usr/bin/env python3
"""Check that a balloon of a tray icon, or a toast of the Windows Runtime, reaches the Linux desktop as a notification.

testdata/native_loader/notification_client.c shows two balloons; with "toast", testdata/native_loader/toast_client.c shows two toasts
and one that asks for no popup. A gdbus put first on PATH records how it is called: each notification must call the notification
service's Notify with the program's name, the title and the text as GVariant strings, and nothing else may be shown. Each call is
recorded in a file of its own, as the notifications are shown by processes that may run at the same time.

usage: native-notification.py RAVEN CLIENT WORKDIR [toast]
"""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import time

# The title and the text of each notification, in the order of their titles.
SHOWN = {
    "balloon": [("'Backup'", "'It\\'s done\\u000aall files'"), ("'Second'", "'Plain text'")],
    "toast": [("'Template title'", "'Template text'"), ("'Title'", "'Line one\\u000aLine two'")],
}
HEAD = ["call", "--session", "--dest", "org.freedesktop.Notifications", "--object-path", "/org/freedesktop/Notifications",
        "--method", "org.freedesktop.Notifications.Notify"]


def recorded(record):
    """The arguments of each call the fake gdbus finished recording."""
    return [call.read_bytes().decode().split("\0")[:-1] for call in record.iterdir() if not call.name.endswith(".part")]


def main():
    raven, client, work = (Path(argument).resolve() for argument in sys.argv[1:4])
    mode = sys.argv[4] if len(sys.argv) > 4 else "balloon"
    expected = [HEAD + [f"'{client.stem}'", "0", "''", title, text, "@as []", "@a{sv} {}", "-1"] for title, text in SHOWN[mode]]
    work.mkdir(parents=True, exist_ok=True)
    folder = work / "bin"
    folder.mkdir(exist_ok=True)
    record = work / "calls"
    shutil.rmtree(record, ignore_errors=True)
    record.mkdir()
    fake = folder / "gdbus"
    fake.write_text('#!/bin/sh\ncall="$RAVEN_GDBUS_RECORD/$$"\nfor argument do printf "%s\\0" "$argument"; done > "$call.part"\nmv "$call.part" "$call"\n')
    fake.chmod(0o755)
    env = os.environ | {"PATH": f"{folder}:{os.environ.get('PATH', '/usr/bin:/bin')}", "RAVEN_GDBUS_RECORD": str(record),
                        "RAVEN_PREFIX": str(work / "prefix")}
    result = subprocess.run([str(raven), "--run-process", "--execution=native", str(client)], env=env, capture_output=True, text=True,
                            timeout=60)
    print(result.stdout, result.stderr, sep="")
    if "Native entry returned 0 " not in result.stdout + result.stderr:
        raise SystemExit("the notification client failed")
    # The notifications are shown by processes of their own, which may finish after the program.
    deadline = time.monotonic() + 10
    calls = []
    while time.monotonic() < deadline:
        calls = recorded(record)
        if len(calls) >= len(expected):
            break
        time.sleep(0.1)
    # A notification that should not have been shown would come as late as the others.
    time.sleep(1)
    calls = recorded(record)
    calls.sort(key=lambda call: call[len(HEAD) + 3:len(HEAD) + 4])
    if calls != expected:
        raise SystemExit(f"notification calls differ: {calls!r}")
    print(f"Each {mode} reached the notification service")


if __name__ == "__main__":
    main()
