#!/usr/bin/env python3
"""Write the source archive and the notices a release ships beside a component built from microsoft-ui-xaml.

The component itself is built on a Windows host by scripts/provision-xaml.py, which needs Visual Studio; this runs anywhere, from
the pinned commit and the same patches, without building anything. release_materials.py lists the component once these are beside it.

usage: xaml_source.py UPSTREAM PATCHES OUTPUT
"""

import gzip
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys

COMMIT = "2e9f33bed06abc771e07d4d4a0f0d1cfe2df9867"


def clear_readonly(action, path, exc_info):
    """Git marks its packed objects read-only; Windows then refuses to delete them until the bit is cleared."""
    if os.path.exists(path):
        os.chmod(path, stat.S_IWRITE)
        action(path)


def main():
    upstream = sys.argv[1]
    patches, output = (Path(value) for value in sys.argv[2:4])
    work = output.parent / (output.name + "-source-tree")
    shutil.rmtree(work, onexc=clear_readonly)
    work.mkdir(parents=True)
    git = ["git", "-C", str(work)]
    subprocess.run([*git, "init", "-q"], check=True)
    subprocess.run([*git, "fetch", "-q", "--depth", "1", upstream, COMMIT], check=True)
    subprocess.run([*git, "checkout", "-q", "FETCH_HEAD"], check=True)
    applied = []
    for change in sorted(patches.glob("*.patch")):
        text = change.read_bytes().replace(b"\r\n", b"\n")
        subprocess.run([*git, "apply", "--cached", "-"], input=text, check=True)
        applied.append(dict(file=change.name, sha256=hashlib.sha256(text).hexdigest()))
    tree = subprocess.check_output([*git, "write-tree"], text=True).strip()
    archive = output / f"microsoft-ui-xaml-{COMMIT[:12]}-source.tar.gz"
    with gzip.open(archive, "wb") as file:
        file.write(subprocess.check_output([*git, "archive", "--format=tar", tree]))
    shutil.rmtree(work, onexc=clear_readonly)
    recipe = json.loads((output / "provenance.json").read_text())
    recipe["source"] = dict(repository=upstream, commit=COMMIT, patches=applied)
    (output / "provenance.json").write_text(json.dumps(recipe, indent=2) + "\n")
    (output / "licenses").mkdir(exist_ok=True)
    for notice in ("LICENSE", "NOTICE.md"):
        shutil.copy2(output / notice, output / "licenses" / notice)
    print(f"{archive.name}: {applied and len(applied)} patches")


if __name__ == "__main__":
    main()
