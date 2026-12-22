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
    optional = header + 24
    wide = struct.unpack_from("<H", image, optional)[0] == 0x20B
    base = struct.unpack_from("<Q" if wide else "<I", image, optional + (24 if wide else 28))[0]
    directories = optional + (112 if wide else 96)
    table = [struct.unpack_from("<IIII", image, optional + optional_size + 40 * index + 8) for index in range(sections)]

    def at(address: int) -> int:
        for virtual_size, start, raw_size, raw in table:
            if start <= address < start + max(virtual_size, raw_size):
                return raw + address - start
        raise ValueError("address outside the image")

    def text(address: int) -> str:
        start = at(address)
        return image[start:image.index(b"\0", start)].decode("latin-1")

    result: dict[str, set[str]] = collections.defaultdict(set)

    def functions(library: str, names: int) -> None:
        step, flag = (8, 1 << 63) if wide else (4, 1 << 31)
        place = at(names)
        while entry := struct.unpack_from("<Q" if wide else "<I", image, place)[0]:
            if not entry & flag:
                result[library.lower()].add(text(entry + 2))
            place += step

    for directory, size, name_field, names_field in ((1, 20, 12, 0), (13, 32, 4, 16)):
        address = struct.unpack_from("<I", image, directories + directory * 8)[0]
        if not address:
            continue
        entry = at(address)
        while name := struct.unpack_from("<I", image, entry + name_field)[0]:
            names = struct.unpack_from("<I", image, entry + names_field)[0] or struct.unpack_from("<I", image, entry + 16)[0]
            # The oldest delay import tables hold addresses instead of offsets.
            shift = base if directory == 13 and not struct.unpack_from("<I", image, entry)[0] & 1 else 0
            functions(text(name - shift), names - shift)
            entry += size
    return result


def exports(path: Path) -> set[str]:
    listing = subprocess.run(["x86_64-w64-mingw32-objdump", "-p", str(path)], capture_output=True, text=True, errors="replace").stdout
    return set(re.findall(r"(?m)^\s*\[\s*\d+\](?: \+base\[\s*\d+\])?\s+(?:[0-9a-f]+\s+)?(\S+)$", listing.partition("[Ordinal/Name Pointer] Table")[2]))


def census(package: str, work: Path) -> tuple[str, dict[str, set[str]], str]:
    folder = work / re.sub(r"\W", "_", package)
    try:
        address, digest = installer(package)
        data = fetch(address)
        if hashlib.sha256(data).hexdigest() != digest.lower():
            raise ValueError("the installer is not the one in the manifest")
        folder.mkdir(parents=True)
        archive = folder / (Path(urllib.parse.urlparse(address).path).name or "installer")
        archive.write_bytes(data)
        unpack(archive, folder / "files")
        found: dict[str, set[str]] = collections.defaultdict(set)
        files = [archive] + [path for path in (folder / "files").rglob("*") if path.is_file() and not path.is_symlink()]
        own = {path.name.lower() for path in files}
        for path in files:
            if path.stat().st_size > LARGEST or path.suffix.lower() in (".sys", ".efi"):
                continue
            with path.open("rb") as stream:
                if stream.read(2) != b"MZ":
                    continue
            try:
                for library, names in imports(path.read_bytes()).items():
                    if library not in own:
                        found[library] |= names
            except (ValueError, struct.error):
                continue
        return package, found, "" if found else "nothing to read"
    except Exception as error:  # one package that moved or went away does not stop the census
        return package, {}, str(error) or type(error).__name__
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def main() -> int:
    packages = [line.split("#")[0].strip() for line in Path(sys.argv[1]).read_text().splitlines()]
    packages = [package for package in packages if package]
    served: dict[str, set[str]] = collections.defaultdict(set)
    for line in Path(sys.argv[2]).read_text().splitlines():
        library, _, name = line.partition("!")
        served[library.lower()].add(name)
    shared: set[str] = set()
    for path in Path(sys.argv[3]).rglob("*.dll"):
        names = exports(path)
        served[path.name.lower()] |= names
        # A component answers for the libraries it stands behind, whatever their names are.
        if path.name.lower().startswith("raven-"):
            shared |= names
    everything = shared.union(*served.values())
    work = Path(sys.argv[4])
    work.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(lambda package: census(package, work), packages))

    missing: dict[tuple[str, str], list[str]] = collections.defaultdict(list)
    absent: dict[str, list[str]] = collections.defaultdict(list)
    read, clean = 0, 0
    for package, found, problem in results:
        if problem:
            print(f"{package}: {problem}", file=sys.stderr)
            continue
        read += 1
        lacking = 0
        for library, names in found.items():
            known = everything if library.startswith(("api-ms-", "ext-ms-")) else served.get(library, set()) | shared
            if library not in served and not library.startswith(("api-ms-", "ext-ms-")):
                absent[library].append(package)
                continue
            for name in names - known:
                missing[library, name].append(package)
                lacking += 1
        clean += not lacking
    ranked = sorted(missing.items(), key=lambda item: (-len(item[1]), item[0]))
    print(f"## Imports Raven does not answer\n\n{read} of {len(packages)} programs read; {clean} import nothing that is missing.\n")
    print("| Function | Library | Programs | Such as |\n|---|---|---:|---|")
    for (library, name), users in ranked[:SHOWN]:
        print(f"| `{name}` | {library} | {len(users)} | {', '.join(sorted(users)[:3])} |")
    print("\n| Library nobody provides | Programs | Such as |\n|---|---:|---|")
    for library, users in sorted(absent.items(), key=lambda item: (-len(item[1]), item[0]))[:80]:
        print(f"| {library} | {len(users)} | {', '.join(sorted(users)[:3])} |")
    (work / "census.json").write_text(json.dumps({"missing": [[library, name, sorted(users)] for (library, name), users in ranked],
                                                  "absent": {library: sorted(users) for library, users in sorted(absent.items())},
                                                  "skipped": {package: problem for package, _, problem in results if problem}}, indent=1))
    return 0 if read else 1


if __name__ == "__main__":
    sys.exit(main())
