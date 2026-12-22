#!/usr/bin/env python3
"""Ranks the system functions real programs import and Raven does not answer, by how many programs need each.

import-census.py PACKAGES SERVED RUNTIME WORK

PACKAGES names one winget package a line; the newest installer of each is downloaded, checked against the hash in its manifest, unpacked
with 7z or innoextract and never run. SERVED is what RAVEN_LIST_SERVED writes, and RUNTIME the directory with the DLLs Raven ships. The
report goes to standard output, and WORK/census.json has the figures behind it.
"""

import collections
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

CATALOG = "https://api.github.com/repos/microsoft/winget-pkgs/contents/manifests/"
LARGEST = 300 << 20
SHOWN = 150


def fetch(url: str, limit: int = LARGEST) -> bytes:
    headers = {"User-Agent": "import-census"}
    if url.startswith("https://api.github.com/") and os.environ.get("GH_TOKEN"):
        headers["Authorization"] = "Bearer " + os.environ["GH_TOKEN"]
    with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=120) as answer:
        data = answer.read(limit + 1)
    if len(data) > limit:
        raise ValueError(f"larger than {limit >> 20} MiB")
    return data


def newest(names: list[str]) -> str:
    def order(name: str) -> list[tuple[int, int, str]]:
        return [(1, int(part), "") if part.isdigit() else (0, 0, part) for part in re.split(r"[.\-+_]", name)]
    return max(names, key=order)


def installer(package: str) -> tuple[str, str]:
    """The address and the SHA-256 of the newest installer, for x64 when there is one."""
    folder = package[0].lower() + "/" + urllib.parse.quote(package.replace(".", "/"))
    versions = [entry["name"] for entry in json.loads(fetch(CATALOG + folder)) if entry["type"] == "dir" and entry["name"][:1].isdigit()]
    if not versions:
        raise ValueError("no versions")
    files = json.loads(fetch(CATALOG + folder + "/" + urllib.parse.quote(newest(versions))))
    manifest = next(entry["download_url"] for entry in files if entry["name"].endswith((".installer.yaml", package + ".yaml")))
    found = []
    # The fields of an installer come in any order, and each entry of the list starts at a dash.
    for entry in re.split(r"(?m)^\s*- (?=\w+:)", fetch(manifest).decode()):
        fields = dict(re.findall(r"(?m)^\s*(Architecture|InstallerUrl|InstallerSha256):\s*['\"]?([^'\"\s]+)", entry))
        if len(fields) == 3:
            found.append(({"x64": 0, "x86": 1, "neutral": 2}.get(fields["Architecture"], 3), fields["InstallerUrl"], fields["InstallerSha256"]))
    if not found:
        raise ValueError("no installer")
    return min(found)[1:]


def unpack(archive: Path, target: Path, depth: int = 0) -> None:
    target.mkdir(parents=True, exist_ok=True)
    quiet = {"stdout": subprocess.DEVNULL, "stderr": subprocess.DEVNULL, "stdin": subprocess.DEVNULL, "timeout": 600}
    if subprocess.run(["innoextract", "-s", "-d", str(target), str(archive)], **quiet).returncode:
        subprocess.run(["7z", "x", "-y", f"-o{target}", str(archive)], **quiet)
    # Installers often hold another package.
    if depth < 2:
        for inner in [path for path in target.rglob("*") if path.is_file() and not path.is_symlink() and
                      path.suffix.lower() in (".msi", ".7z", ".zip", ".cab", ".nupkg", ".msix")][:20]:
            unpack(inner, inner.with_name(inner.name + ".d"), depth + 1)


def imports(image: bytes) -> dict[str, set[str]]:
    """The functions a PE file imports by name, at start and on first use."""
    if image[:2] != b"MZ":
        return {}
    header = struct.unpack_from("<I", image, 60)[0]
    if image[header:header + 4] != b"PE\0\0":
        return {}
    sections, optional_size = struct.unpack_from("<H", image, header + 6)[0], struct.unpack_from("<H", image, header + 20)[0]
