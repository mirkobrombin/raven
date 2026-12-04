#!/usr/bin/env python3
"""Build the pinned microsoft-ui-xaml (WinUI, MIT) from source on a Windows host, the base of Raven's Windows.UI.Xaml.

The upstream build runs only with Visual Studio's tools, so this recipe runs on a Windows runner and follows the steps of upstream's own
GitHub build (.github/scripts/build-pr.ps1 at the pinned commit). The build downloads closed Microsoft packages it compiles and links
against (FrameworkUdk, InteractiveExperiences, Foundation); none of their files may leave this recipe. Only what the build produced from
source is kept: a program or resource file the build did not write itself, or one named like those closed parts, is left out and
listed in provenance.json."""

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
# Parts of the runtime that are not open source; the build copies some of them next to its own output.
CLOSED = ("microsoft.internal.frameworkudk", "microsoft.ui.xaml.internal", "microsoft.windowsappruntime", "microsoft.ui.composition",
          "microsoft.ui.input", "microsoft.ui.windowing", "microsoft.ui.content", "microsoft.ui.dispatching", "coremessagingxp",
          "dcompi", "dwmcorei", "marshal", "wuceffectsi", "interactiveexperiences", "microsoft.directmanipulation", "microsoft.ui.dll",
          "microsoft.inputstatemanager", "microsoft.web.webview2", "webview2loader", "winuiedit", "dwmscenei", "mrm",
          "microsoft.graphics.display", "microsoft.ui.designer", "microsoft.ui.xaml.controls.charts")
# Files a build can produce; any of them the build did not produce came from a downloaded package.
BINARIES = (".dll", ".winmd", ".pri", ".exe", ".mui")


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
    # Every program and resource file the build wrote outside its packaging folder; packaging also copies the closed packages' files.
    output = source / "BuildOutput"
    packaging = output / "packaging"
    return {digest(path) for path in output.rglob("*")
            if path.is_file() and path.suffix.lower() in BINARIES and packaging not in path.parents}


def collect(source, arch, output):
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
        if (path.suffix.lower() in BINARIES and sha not in built) or any(path.name.lower().startswith(prefix) for prefix in CLOSED):
            left.append(dict(file=name, sha256=sha))
            continue
        target = output / "bin" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)
        kept.append(dict(file=name, sha256=sha))
    if not any(entry["file"].lower().endswith("microsoft.ui.xaml.dll") for entry in kept):
        raise RuntimeError("the build produced no Microsoft.UI.Xaml.dll")
    for notice in ("LICENSE", "NOTICE.md"):
        shutil.copy2(source / notice, output / notice)
    (output / "provenance.json").write_text(json.dumps(dict(
        project="microsoft-ui-xaml", repository=REPOSITORY, commit=COMMIT, license="MIT", arch=arch, configuration=CONFIGURATION,
        built=kept, left_out=left), indent=2) + "\n")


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
    build(source, args.arch)
    collect(source, args.arch, output)
    print(output)


if __name__ == "__main__":
    main()
