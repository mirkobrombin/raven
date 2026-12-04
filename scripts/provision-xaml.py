#!/usr/bin/env python3
"""Build the pinned microsoft-ui-xaml (WinUI, MIT) from source on a Windows host, the base of Raven's Windows.UI.Xaml.

The upstream build runs only with Visual Studio's tools, so this recipe runs on a Windows runner and follows the steps of upstream's own
GitHub build (.github/scripts/build-pr.ps1 at the pinned commit). The build downloads closed Microsoft packages it compiles and links
against (FrameworkUdk, InteractiveExperiences, Foundation); none of their files may leave this recipe. Only what the build produced from
source is kept: a file not among the products upstream declares, or one the build did not write itself, is left out and listed in
provenance.json. Raven's changes to the source, the patches in native/guest/raven-xaml/mux, are applied before the build and listed there
too."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

REPOSITORY = "https://github.com/microsoft/microsoft-ui-xaml.git"
COMMIT = "2e9f33bed06abc771e07d4d4a0f0d1cfe2df9867"
FLAVORS = {"x64": "x64fre", "x86": "x86fre"}
CONFIGURATION = "Release"
# What the build makes from source, as upstream's eng/productmetadata.props lists it; everything else in the payload is closed, from a
# package (the other languages' resources come from an internal localization package).
PRODUCTS = ("native/microsoft.ui.xaml.dll", "native/microsoft.ui.xaml.phone.dll", "native/microsoft.ui.xaml.controls.dll",
            "native/microsoft.ui.xaml.controls.pri", "native/microsoft.ui.xaml.controls.tabular.dll",
            "native/microsoft.ui.xaml.controls.tabular.pri", "native/microsoft.ui.xaml.resources.common.dll",
            "native/microsoft.ui.xaml.resources.19h1.dll", "native/en-us/microsoft.ui.xaml.dll.mui",
            "native/en-us/microsoft.ui.xaml.phone.dll.mui")
ASSETS = "native/microsoft.ui.xaml/assets/"
PATCHES = Path(__file__).resolve().parents[1] / "native/guest/raven-xaml/mux"


def digest(path):
    state = hashlib.sha256()
    with Path(path).open("rb") as source:
        for block in iter(lambda: source.read(1 << 20), b""):
            state.update(block)
    return state.hexdigest()


def fetch(source):
    if (source / ".git").is_dir():
        subprocess.run(["git", "-C", str(source), "checkout", "-q", "--force", COMMIT], check=True)
        return
    source.mkdir(parents=True, exist_ok=True)
    subprocess.run(["git", "-C", str(source), "init", "-q"], check=True)
    # SourceLink reads the repository address from the origin remote and fails the build without one.
    subprocess.run(["git", "-C", str(source), "remote", "add", "origin", REPOSITORY], check=True)
    subprocess.run(["git", "-C", str(source), "fetch", "-q", "--depth", "1", "origin", COMMIT], check=True)
    subprocess.run(["git", "-C", str(source), "checkout", "-q", "FETCH_HEAD"], check=True)


def patch(source):
    """Applies Raven's patches to the index, whose files have the repository's line ends, and writes them out as the checkout's own.
    A checkout of Raven on Windows may give the patches CRLF line ends, which the index's lines do not have."""
    applied = []
    for change in sorted(PATCHES.glob("*.patch")):
        text = change.read_bytes().replace(b"\r\n", b"\n")
        subprocess.run(["git", "-C", str(source), "apply", "--cached", "-"], input=text, check=True)
        applied.append(dict(file=change.name, sha256=hashlib.sha256(text).hexdigest()))
    subprocess.run(["git", "-C", str(source), "checkout", "--", "."], check=True)
    return applied


def build(source, arch):
    # init.cmd asks for long paths through an elevation prompt that cannot appear on a runner; the runner's account may set it directly.
    import winreg
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Control\FileSystem", 0, winreg.KEY_SET_VALUE) as key:
        winreg.SetValueEx(key, "LongPathsEnabled", 0, winreg.REG_DWORD, 1)
    # Upstream drops the runner's service tokens before building, so no build tool can reach the job's caches or credentials.
    env = {name: value for name, value in os.environ.items() if not name.startswith("ACTIONS_") and name != "GITHUB_TOKEN"}
    # The hosted runner has two processors; more compilers at once run out of memory (C1076).
    env.update(CL="/MP2", BuildPlatform=arch, NUGET_PACKAGES=str(source / "packages"), DOTNET_CLI_TELEMETRY_OPTOUT="1", DOTNET_NOLOGO="1")
    logs = source / "BuildOutput" / "binlogs"
    logs.mkdir(parents=True, exist_ok=True)
    common = f"/p:Platform={arch} /p:Configuration={CONFIGURATION} /restore /m /ds:false"
    steps = [f"init.cmd {FLAVORS[arch]} /nopgo",
             f"msbuild XamlCompilerPrerequisites.sln {common} /binaryLogger:{logs}\\prerequisites.binlog",
             f"msbuild Microsoft.UI.Xaml-Product.sln {common} /binaryLogger:{logs}\\product.binlog",
             f"msbuild controls\\dev\\dll\\Microsoft.UI.Xaml.Controls.vcxproj {common} /binaryLogger:{logs}\\controls.binlog",
             "pack.component.cmd"]
    subprocess.run(["cmd", "/c", " && ".join(steps)], cwd=source, env=env, check=True)


def built_digests(source):
    # The compilers and linkers write under obj; the build also copies the closed packages' files into its bin and packaging folders.
    return {digest(path) for path in (source / "BuildOutput" / "obj").rglob("*") if path.is_file()}


def tlog_text(log):
    # Most tools write their .tlog files in UTF-16 with a byte order mark; some write them in UTF-16 without one, or in UTF-8.
    data = log.read_bytes()
    if data.startswith((b"\xff\xfe", b"\xfe\xff")):
        return data.decode("utf-16", errors="replace")
    if len(data) > 1 and data[1:2] == b"\0":
        return data.decode("utf-16-le", errors="replace")
    return data.decode("utf-8", errors="replace")


def package_inputs(source):
    # The compilers and linkers log every file they read in their .tlog files (one upper-case path a line). The ones under the
    # packages folder are what the products took from packages, closed or open: headers compiled in and libraries linked in.
    packages = str(source / "packages").upper() + "\\"
    found = {}
    for log in (source / "BuildOutput" / "obj").rglob("*.read.*.tlog"):
        for line in tlog_text(log).splitlines():
            line = line.strip().lstrip("^")
            if line.startswith(packages):
                package, _, rest = line[len(packages):].partition("\\")
                found.setdefault(package.lower(), set()).add(rest.lower().replace("\\", "/"))
    return {package: sorted(files) for package, files in sorted(found.items())}


def collect(source, arch, output, patches):
    payload = source / "BuildOutput" / "packaging" / CONFIGURATION / "runtimes-framework" / f"win-{arch}"
    if not payload.is_dir():
        raise RuntimeError(f"the build left no runtime payload at {payload}")
    built = built_digests(source)
    kept, left = [], []
    for path in sorted(payload.rglob("*")):
        if not path.is_file():
            continue
        name = path.relative_to(payload).as_posix()
        sha = digest(path)
        product = name.lower() in PRODUCTS and sha in built
        if not product and not name.lower().startswith(ASSETS):
            left.append(dict(file=name, sha256=sha))
            continue
        target = output / "bin" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)
        kept.append(dict(file=name, sha256=sha))
    missing = set(PRODUCTS) - {entry["file"].lower() for entry in kept}
    if missing:
        raise RuntimeError(f"the payload lacks these products of the build: {', '.join(sorted(missing))}")
    # The public metadata MIDL wrote from upstream's interface definitions, which Raven's Windows.UI.Xaml is generated against.
    metadata = sorted((source / "BuildOutput" / "obj").glob("*/MergedWinMD/Merged/Microsoft.UI.Xaml.winmd"))
    if len(metadata) != 1:
        raise RuntimeError(f"expected one merged Microsoft.UI.Xaml.winmd, found {len(metadata)}")
    shutil.copy2(metadata[0], output / "Microsoft.UI.Xaml.winmd")
    kept.append(dict(file="Microsoft.UI.Xaml.winmd", sha256=digest(metadata[0])))
    # The linker's symbols for the libraries kept, written from the same sources, so a failure inside them can be read by function.
    for entry in list(kept):
        stem = Path(entry["file"]).stem.lower()
        if not entry["file"].lower().endswith(".dll"):
            continue
        # A compiler's own file of the same name may sit beside the linker's, which is the largest.
        symbols = [path for path in (source / "BuildOutput" / "obj").rglob("*.pdb") if path.stem.lower() == stem]
        if symbols:
            linked = max(symbols, key=lambda path: path.stat().st_size)
            target = output / "symbols" / linked.name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(linked, target)
            kept.append(dict(file="symbols/" + linked.name, sha256=digest(linked)))
    # Kept beside the products, not among them: the list says which package files the build compiled or linked into them.
    (output / "package-inputs.json").write_text(json.dumps(package_inputs(source), indent=1) + "\n")
    for notice in ("LICENSE", "NOTICE.md"):
        shutil.copy2(source / notice, output / notice)
    (output / "provenance.json").write_text(json.dumps(dict(
        project="microsoft-ui-xaml", repository=REPOSITORY, commit=COMMIT, license="MIT", arch=arch, configuration=CONFIGURATION,
        patches=patches, built=kept, left_out=left), indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description="Build the pinned microsoft-ui-xaml from source on Windows")
    parser.add_argument("--arch", choices=sorted(FLAVORS), required=True)
    parser.add_argument("--source", type=Path, default=Path("C:/mux"), help="a short path: the build's own paths are long")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    source = args.source.resolve()
    output = args.output.resolve()
    shutil.rmtree(output, ignore_errors=True)
    output.mkdir(parents=True)
    fetch(source)
    patches = patch(source)
    build(source, args.arch)
    collect(source, args.arch, output, patches)
    print(output)


if __name__ == "__main__":
    main()
