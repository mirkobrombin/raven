#!/usr/bin/env python3
"""Build Microsoft's C++ standard library (the STL, Apache-2.0 with LLVM exceptions) from its public source on a Windows host.

The five libraries programs of Visual C++ 2015 and later load, msvcp140.dll and its satellites, come from the pinned commit unmodified, with
upstream's own CMake build, which needs Visual Studio's compiler; nothing else of the build is kept, Visual Studio's libraries least of all.
Beside them goes a program of Raven's tests, built with the same compiler against the libraries as a program ships, and upstream's license
and notices. provenance.json says how each file was made.

usage: provision-cxx.py --arch x64|x86 --output DIRECTORY
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

REPOSITORY = "https://github.com/microsoft/STL.git"
TAG = "vs-2022-17.14"
COMMIT = "1f6e5b16ec02216665624c1e762f3732605cf2b4"
# The build's targets and the library each makes, once its suffix for builds beside the installed ones is left out.
LIBRARIES = {"msvcp": "msvcp140.dll", "msvcp_1": "msvcp140_1.dll", "msvcp_2": "msvcp140_2.dll", "msvcp_atomic_wait": "msvcp140_atomic_wait.dll",
             "msvcp_codecvt_ids": "msvcp140_codecvt_ids.dll"}
FOLDERS = {"x64": "amd64", "x86": "i386"}
CLIENT = Path(__file__).resolve().parents[1] / "testdata/native_loader/cxx_library_client.cpp"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def fetch(source):
    source.mkdir(parents=True, exist_ok=True)
    git = ["git", "-C", str(source)]
    subprocess.run([*git, "init", "-q"], check=True)
    subprocess.run([*git, "fetch", "-q", "--depth", "1", REPOSITORY, COMMIT], check=True)
    subprocess.run([*git, "checkout", "-q", "--force", "FETCH_HEAD"], check=True)
    # Boost.Math, which the special functions of msvcp140_2.dll come from, is a submodule at the commit upstream names.
    subprocess.run([*git, "submodule", "update", "-q", "--init", "--depth", "1", "boost-math"], check=True)
    return subprocess.check_output([*git, "rev-parse", "HEAD:boost-math"], text=True).strip()


def compiler_environment(arch):
    """What the environment of Visual Studio's command prompt for the architecture holds."""
    finder = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    root = subprocess.check_output([str(finder), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                                    "-property", "installationPath"], text=True).strip()
    # The job's tokens stay out of the build's reach.
    env = {name: value for name, value in os.environ.items() if not name.startswith("ACTIONS_") and name != "GITHUB_TOKEN"}
    script = Path(root) / "VC/Auxiliary/Build/vcvarsall.bat"
    said = subprocess.check_output(f'cmd /s /c ""{script}" {arch} >nul && set"', env=env, text=True, errors="replace")
    return dict(line.split("=", 1) for line in said.splitlines() if "=" in line and not line.startswith("="))


def main():
    parser = argparse.ArgumentParser(description="Build Microsoft's C++ standard library from source on Windows")
    parser.add_argument("--arch", choices=sorted(FOLDERS), required=True)
    parser.add_argument("--source", type=Path, default=Path("C:/stl"))
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    source, output = args.source.resolve(), args.output.resolve()
    shutil.rmtree(output, ignore_errors=True)
    output.mkdir(parents=True)
    math = fetch(source)
    env = compiler_environment(args.arch)
    build = source / "out"
    tool = shutil.which("cmake", path=env.get("PATH") or env.get("Path"))
    subprocess.run([tool, "-G", "Ninja", "-S", str(source), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_CXX_COMPILER=cl",
                    "-DVCLIBS_SUFFIX=", "-DBUILD_TESTING=OFF"], env=env, check=True)
    subprocess.run([tool, "--build", str(build), "--target", *LIBRARIES], env=env, check=True)
    for name in LIBRARIES.values():
        shutil.copy2(build / "out" / "bin" / FOLDERS[args.arch] / name, output / name)
    for notice in ("LICENSE.txt", "NOTICE.txt"):
        shutil.copy2(source / notice, output / notice)
    test = output / "test"
    test.mkdir()
    compiler = shutil.which("cl", path=env.get("PATH") or env.get("Path"))
    subprocess.run([compiler, "/nologo", "/std:c++20", "/O2", "/MD", "/EHsc", "/W3", str(CLIENT), f"/Fe{test / 'cxx-library.exe'}", f"/Fo{build / 'client.obj'}",
                    "/link", "/subsystem:console"], env=env, check=True)
    version = subprocess.run([compiler], env=env, capture_output=True, text=True, errors="replace").stderr.splitlines()[0]
    record = dict(repository=REPOSITORY, tag=TAG, commit=COMMIT, boost_math=math, architecture=args.arch, compiler=version,
                  files={path.relative_to(output).as_posix(): digest(path) for path in sorted(output.rglob("*")) if path.is_file()})
    (output / "provenance.json").write_text(json.dumps(record, indent=2) + "\n")
    print(output)


if __name__ == "__main__":
    main()
