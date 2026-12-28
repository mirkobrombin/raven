#!/usr/bin/env python3

import argparse
import hashlib
import io
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile

from component_licenses import mark_patched_sources
import downloads

REPOSITORY = Path(__file__).resolve().parent.parent

# The files that carry a project's license terms, which a release keeps with the libraries built from it.
NOTICES = ("LICENSE", "LICENCE", "COPYING", "NOTICE", "AUTHORS", "COPYRIGHT")


def pack(tree, root, archive):
    """A source tree as a gzip tar that does not depend on when or by whom it was made, without the version control data."""
    def clean(info):
        if "/.git" in "/" + info.name.split("/", 1)[-1] or info.name.endswith("/.git"):
            return None
        info.mtime, info.uid, info.gid, info.uname, info.gname = 0, 0, 0, "", ""
        return info
    partial = archive.with_suffix(archive.suffix + ".partial")
    with partial.open("wb") as raw, tarfile.open(fileobj=raw, mode="w:gz", format=tarfile.PAX_FORMAT) as output:
        for path in sorted(tree.rglob("*")):
            if ".git" in path.relative_to(tree).parts:
                continue
            info = clean(output.gettarinfo(str(path), f"{root}/{path.relative_to(tree).as_posix()}"))
            if info is None:
                continue
            if info.isfile():
                with path.open("rb") as data:
                    output.addfile(info, data)
            else:
                output.addfile(info)
    partial.rename(archive)


def source_material(destination, component, package):
    """The source of the libraries a release ships, with their license notices: the commit of the release's tag with every submodule it
    builds with, which the tag's archive leaves out."""
    pinned = package.get("source")
    if not pinned:
        return None
    archive = destination / f'{component}-{package["version"]}-source.tar.gz'
    notices = destination / "licenses" / component
    if "url" in pinned:
        downloads.fetch(pinned["url"], archive, pinned["sha256"], f"source archive of {component}")
    elif not archive.exists():
        work = Path(tempfile.mkdtemp(prefix=".tmp-", dir=destination))
        try:
            tree = work / component
            subprocess.run(["git", "init", "-q", str(tree)], check=True)
            subprocess.run(["git", "-C", str(tree), "fetch", "-q", "--depth=1", pinned["repository"], pinned["commit"]], check=True)
            subprocess.run(["git", "-C", str(tree), "checkout", "-q", "FETCH_HEAD"], check=True)
            head = subprocess.run(["git", "-C", str(tree), "rev-parse", "HEAD"], check=True, capture_output=True, text=True).stdout.strip()
            if head != pinned["commit"]:
                raise RuntimeError(f"source commit differs: {component}")
            # The submodules' commits are recorded in the pinned commit, so the whole tree follows from it.
            subprocess.run(["git", "-C", str(tree), "submodule", "update", "-q", "--init", "--recursive"], check=True)
            pack(tree, f'{component}-{package["version"]}', archive)
        finally:
            shutil.rmtree(work, ignore_errors=True)
    if not notices.exists():
        with tarfile.open(archive, "r:gz") as source:
            for member in source:
                parts = Path(member.name).parts
                if member.isfile() and (parts[-1].split(".")[0].upper() in NOTICES or "LICENSES" in parts[:-1]):
                    target = notices / Path(*parts[1:])
                    target.parent.mkdir(parents=True, exist_ok=True)
                    with source.extractfile(member) as data:
                        target.write_bytes(data.read())
    return {"component": component, "version": package["version"], "archive": archive.name, "sha256": downloads.digest(archive),
            **pinned}


def build_patched(destination, component, package, archive):
    """The libraries a release ships with Raven's patches, built from its pinned source as the project builds its own releases: the
    records of what was installed."""
    patched, version = package["patched"], package["version"]
    patches = sorted((REPOSITORY / patched["directory"]).glob("*.patch"))
    installed = []
    work = Path(tempfile.mkdtemp(prefix=".tmp-", dir=destination))
    try:
        with tarfile.open(archive, "r:gz") as source:
            source.extractall(work, filter="data")
        tree = work / f"{component}-{version}"
        for patch in patches:
            subprocess.run(["patch", "-p1", "--forward", "--silent", "-i", str(patch)], cwd=tree, check=True)
        mark_patched_sources(tree, patches, "2026-12-28")
        for architecture, cross in (("pe64", "build-win64.txt"), ("pe32", "build-win32.txt")):
            built = work / architecture
            subprocess.run(["meson", "setup", "--cross-file", str(tree / cross), "--buildtype", "release", "--strip", *patched["options"],
                            str(built), str(tree)], check=True)
            subprocess.run(["ninja", "-C", str(built), *(f"{folder}/{dll}" for dll, folder in patched["dlls"].items())], check=True)
            for dll, folder in patched["dlls"].items():
                target = destination / component / architecture / dll
                target.parent.mkdir(parents=True, exist_ok=True)
                # The release's own build strips each library as it installs it.
                strip = ("x86_64" if architecture == "pe64" else "i686") + "-w64-mingw32-strip"
                subprocess.run([strip, "-o", str(target), str(built / folder / dll)], check=True)
                installed.append({"component": component, "version": version, "architecture": architecture,
                                  "path": str(target.relative_to(destination)), "sha256": downloads.digest(target),
                                  "patches": {patch.name: downloads.digest(patch) for patch in patches}})
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print(f"{component} {version}: {len(installed)} DLLs built with {len(patches)} patches")
    return installed


def provision(destination, manifest):
    destination.mkdir(parents=True, exist_ok=True)
    installed, sources = [], []
    for component, package in manifest.items():
        archive = downloads.fetch(package["url"], destination / package["archive"], package["sha256"], f"archive of {component}",
                                  size=package["size"])

        expected = {
            f'{package["archive_root"]}/{folder}/{dll}': (architecture, dll)
            for architecture, folder in package["architectures"].items()
            for dll in package["dlls"] if dll not in package.get("patched", {}).get("dlls", {})
        }
        if archive.suffix == ".zst":
            decoded = subprocess.run(["zstd", "-dc", str(archive)], check=True, capture_output=True)
            source = tarfile.open(fileobj=io.BytesIO(decoded.stdout), mode="r:")
        else:
            source = tarfile.open(archive, mode="r:gz")
        with source:
            found = set()
            for member in source:
                if member.name not in expected:
                    continue
                if not member.isfile() or member.name in found:
                    raise RuntimeError(f"invalid DLL archive entry: {member.name}")
                architecture, dll = expected[member.name]
                with source.extractfile(member) as data:
                    content = data.read()
                actual = hashlib.sha256(content).hexdigest()
                target = destination / component / architecture / dll
                target.parent.mkdir(parents=True, exist_ok=True)
                if target.exists():
                    if downloads.digest(target) != actual:
                        raise RuntimeError(f"cached DLL differs: {target}")
                else:
                    with target.open("xb") as output:
                        output.write(content)
                installed.append({"component": component, "version": package["version"],
                                  "architecture": architecture, "path": str(target.relative_to(destination)),
                                  "sha256": actual})
                found.add(member.name)
            if found != expected.keys():
                raise RuntimeError(f"missing DLLs in {component}: {sorted(expected.keys() - found)}")
        print(f'{component} {package["version"]}: {len(found)} DLLs verified')
        material = source_material(destination, component, package)
        if material:
            sources.append(material)
        if "patched" in package:
            installed += build_patched(destination, component, package, destination / material["archive"])
    (destination / "installed.json").write_text(json.dumps(installed, indent=2) + "\n")
    (destination / "provenance.json").write_text(json.dumps(dict(
        binaries=[{key: package[key] for key in ("version", "url", "sha256")} | {"component": component} for component, package in manifest.items()],
        sources=sources, installed=installed), indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description="Provision pinned Raven graphics DLLs without installing into a prefix")
    parser.add_argument("--destination", type=Path, required=True)
    arguments = parser.parse_args()
    manifest_path = REPOSITORY / "native/graphics/backends.json"
    try:
        provision(arguments.destination.resolve(), json.loads(manifest_path.read_text()))
    except (OSError, RuntimeError, subprocess.CalledProcessError, tarfile.TarError) as error:
        parser.exit(1, f"graphics provisioning failed: {error}\n")


if __name__ == "__main__":
    main()
