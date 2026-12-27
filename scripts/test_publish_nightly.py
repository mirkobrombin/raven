#!/usr/bin/env python3
"""Tests of .github/scripts/publish-nightly.sh with a gh that keeps the releases in a file: the new nightly takes the place of the old one
once its files are uploaded, and the old one stays when GitHub refuses the new release or an upload fails."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / ".github" / "scripts" / "publish-nightly.sh"
OLD, NEW = "a" * 40, "b" * 40

GH = """#!%s
import json, os, sys

path = os.environ["STATE"]
state = json.load(open(path))
releases = state["releases"]
command, arguments = sys.argv[1:3], sys.argv[3:]


def option(name):
    return arguments[arguments.index(name) + 1]


if command[0] == "api":
    if command[1].endswith("/contents/.github?ref=main"):
        print(state["main_workflows"])
    elif "/contents/.github?ref=" in command[1]:
        print("built")
    else:
        print("main")
elif command == ["release", "create"]:
    if state["refuse"]:
        sys.exit("HTTP 403: Resource not accessible by integration")
    releases[arguments[0]] = {"commit": option("--target"), "draft": "--draft" in arguments, "files": []}
elif arguments[0] not in releases:
    sys.exit("release not found")
elif command == ["release", "delete"]:
    del releases[arguments[0]]
elif command == ["release", "upload"]:
    if state["break_upload"]:
        sys.exit("HTTP 502")
    releases[arguments[0]]["files"] += [os.path.basename(file) for file in arguments[1:]]
elif command == ["release", "edit"]:
    if option("--tag") in releases:
        sys.exit("already_exists")
    releases[option("--tag")] = dict(releases.pop(arguments[0]), draft="--draft=false" not in arguments)
json.dump(state, open(path, "w"))
""" % sys.executable

PUBLISHED = {"commit": OLD, "draft": False, "files": ["old.tar.gz"]}
REPLACED = {"commit": NEW, "draft": False, "files": ["new.tar.gz", "SHA256SUMS"]}


class Publish(unittest.TestCase):
    def publish(self, releases, event="schedule", refuse=False, main_workflows="built", break_upload=False):
        with tempfile.TemporaryDirectory() as folder:
            gh, state = Path(folder, "gh"), Path(folder, "state.json")
            gh.write_text(GH)
            gh.chmod(0o755)
            state.write_text(json.dumps({"releases": releases, "refuse": refuse, "main_workflows": main_workflows,
                                         "break_upload": break_upload}))
            environment = dict(os.environ, PATH=f"{folder}:{os.environ['PATH']}", STATE=str(state), GH_REPO="owner/raven",
                               GITHUB_EVENT_NAME=event)
            run = subprocess.run([str(SCRIPT), NEW, "dist/new.tar.gz", "dist/SHA256SUMS"], env=environment, text=True,
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            return run.returncode, run.stdout, json.loads(state.read_text())["releases"]

    def test_replaces_the_published_nightly(self):
        code, output, releases = self.publish({"nightly": PUBLISHED})
        self.assertEqual((code, releases), (0, {"nightly": REPLACED}), output)

    def test_publishes_without_a_nightly(self):
        code, output, releases = self.publish({})
        self.assertEqual((code, releases), (0, {"nightly": REPLACED}), output)

    def test_removes_the_draft_of_a_failed_run(self):
        code, output, releases = self.publish({"nightly": PUBLISHED, "nightly-next": {"commit": OLD, "draft": True, "files": ["part"]}})
        self.assertEqual((code, releases), (0, {"nightly": REPLACED}), output)

    def test_scheduled_night_keeps_the_nightly_when_the_workflows_changed(self):
        code, output, releases = self.publish({"nightly": PUBLISHED}, refuse=True, main_workflows="changed")
        self.assertEqual((code, releases), (0, {"nightly": PUBLISHED}), output)
        self.assertIn("::warning::the workflows on main are no longer those of " + NEW, output)

    def test_run_by_hand_fails_when_the_workflows_changed(self):
        code, output, releases = self.publish({"nightly": PUBLISHED}, "workflow_dispatch", refuse=True, main_workflows="changed")
        self.assertEqual((code, releases), (1, {"nightly": PUBLISHED}), output)
        self.assertIn("::error::the workflows on main are no longer those of " + NEW, output)

    def test_any_other_refusal_fails_and_keeps_the_nightly(self):
        code, output, releases = self.publish({"nightly": PUBLISHED}, refuse=True)
        self.assertEqual((code, releases), (1, {"nightly": PUBLISHED}), output)
        self.assertNotIn("::warning::", output)

    def test_failed_upload_keeps_the_nightly(self):
        code, output, releases = self.publish({"nightly": PUBLISHED}, break_upload=True)
        self.assertNotEqual(code, 0, output)
        self.assertEqual(releases["nightly"], PUBLISHED)


if __name__ == "__main__":
    unittest.main()
