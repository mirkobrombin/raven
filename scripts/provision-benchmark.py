#!/usr/bin/env python3
"""Make the directory of programs scripts/benchmark-suite.py runs: the ones built here, and applications in the exact release measured."""

import argparse
import os
from pathlib import Path
import random
import shutil
import subprocess
import tarfile
import tempfile
import zipfile

import downloads

GITHUB = "https://github.com/"
CLASSICUBE = "33891a4e7e586941240261bc911312f228be57d3"
DOWNLOADS = {
    "7zip.exe": (GITHUB + "ip7z/7zip/releases/download/24.09/7z2409-x64.exe", "bdd1a33de78618d16ee4ce148b849932c05d0015491c34887846d431d29f308e"),
    "7zip.msi": (GITHUB + "ip7z/7zip/releases/download/24.09/7z2409-x64.msi", "ec6af1ea0367d16dde6639a89a080a524cebc4d4bedfe00ed0cac4b865a918d8"),
    "7zip-extra.7z": (GITHUB + "ip7z/7zip/releases/download/24.09/7z2409-extra.7z", "43ae97658d0fc5b4eec4d409d85f7bed74a80945fd5704333a3599e0bd79b5fc"),
    "npp.exe": (GITHUB + "notepad-plus-plus/notepad-plus-plus/releases/download/v8.7.6/npp.8.7.6.Installer.x64.exe",
                "457e9434e87e1bbd305b2ea0d37bca0b324410bfeeff107449e6388fdb2cc183"),
    "npp.zip": (GITHUB + "notepad-plus-plus/notepad-plus-plus/releases/download/v8.7.6/npp.8.7.6.portable.x64.zip",
                "8947bbdf3b87f466dea39ccab2f992177a132404b3907a669a4483484fc691cc"),
    "winmerge.exe": (GITHUB + "WinMerge/winmerge/releases/download/v2.16.44/WinMerge-2.16.44-x64-Setup.exe",
                     "055e960261fc31723856082d2bf1aec2bcc2c71f1ae2d759efec3d766affeaec"),
    "sqlite.zip": ("https://www.sqlite.org/2025/sqlite-tools-win-x64-3500400.zip", "8ce18347ea86a1ce65f33b533d2f144d8d1237140529fbf818574ca11fa13ad5"),
    "classicube.tar.gz": (GITHUB + f"ClassiCube/ClassiCube/archive/{CLASSICUBE}.tar.gz", "2beda1247d1076843fc20851d191e9830e9b5fe036b1dbc189f2fa1698602db0"),
    "classicube-textures.zip": ("https://www.classicube.net/static/default.zip", "55eac12a9727d209b42694d07dfdca8d50349779ab77ffc11a31d2cb66b45635"),
}
# Each program, its source and the libraries it imports.
BUILT = (
    ("startup.exe", "benchmark/startup.c", ()),
    ("hotpath.exe", "benchmark/hotpath.c", ()),
    ("files.exe", "benchmark/files.c", ("user32", "advapi32")),
    ("desktop.exe", "benchmark/desktop.c", ("user32", "gdi32")),
    ("direct3d/present_rate.exe", "d3d11/present_rate.c", ("user32", "d3d11", "dxgi", "dxguid")),
    ("direct3d/game_load9.exe", "d3d9/game_load9.c", ("user32", "d3d9", "dxguid")),
    ("direct3d/game_load.exe", "d3d11/game_load.c", ("user32", "d3d11", "dxgi", "dxguid")),
    ("direct3d/game_load12.exe", "d3d12/game_load12.c", ("user32", "d3d12", "dxgi", "dxguid")),
)
DIRECT3D = ("d3d9.dll", "d3d11.dll", "dxgi.dll", "d3d10core.dll", "d3d12.dll", "d3d12core.dll")


def build(output, source):
    for program, code, libraries in BUILT:
        # msvcrt for the copies and fills of memory the compiler writes itself.
        subprocess.run(["x86_64-w64-mingw32-gcc", "-O2", "-nostdlib", "-fno-stack-protector", "-fno-builtin", "-Wl,--entry,entry,--no-insert-timestamp",
                        "-o", str(output / program), str(source / "testdata" / code), *(f"-l{name}" for name in libraries), "-lkernel32", "-lmsvcrt"],
                       check=True)


def build_classicube(archive, textures, output, source, scratch):
    with tarfile.open(archive) as upstream:
        upstream.extractall(scratch, filter="data")
    tree = scratch / f"ClassiCube-{CLASSICUBE}"
    for name in ("src/Game.c", "src/Server.c"):
        (tree / name).write_bytes((tree / name).read_bytes().replace(b"\r\n", b"\n"))
    subprocess.run(["patch", "-p1", "-i", str(source / "testdata/classicube/benchmark.patch")], cwd=tree, check=True)
    subprocess.run(["make", "windows", "CC=x86_64-w64-mingw32-gcc", "CFLAGS+=-DCC_GFX_BACKEND=CC_GFX_BACKEND_D3D11 -DCC_BENCH_FPS", "-j4"],
                   cwd=tree, check=True)
    (output / "texpacks").mkdir(parents=True)
    shutil.copy(tree / "ClassiCube.exe", output)
    shutil.copy(textures, output / "texpacks/default.zip")
    (output / "options.txt").write_text("fpslimit=LimitNone\nwindow-width=640\nwindow-height=480\nviewdist=128\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--direct3d", type=Path, required=True, help="the directory of the DXVK and vkd3d-proton libraries every runtime gets")
    args = parser.parse_args()
    source, output = Path(__file__).resolve().parents[1], args.output.resolve()
    (output / "direct3d").mkdir(parents=True)
    build(output, source)
    with tempfile.TemporaryDirectory(dir=output) as folder:
        scratch = Path(folder)
        files = {name: downloads.fetch(url, scratch / name, checksum, name) for name, (url, checksum) in DOWNLOADS.items()}
        for name in ("7zip.exe", "7zip.msi", "npp.exe", "winmerge.exe"):
            shutil.copy(files[name], output)
        with zipfile.ZipFile(files["npp.zip"]) as portable:
            portable.extractall(output / "npp")
        with zipfile.ZipFile(files["sqlite.zip"]) as tools:
            tools.extract("sqlite3.exe", output)
        subprocess.run(["bsdtar", "-xf", str(files["7zip-extra.7z"]), "--strip-components=1", "-C", str(output), "x64/7za.exe"], check=True)
        build_classicube(files["classicube.tar.gz"], files["classicube-textures.zip"], output / "classicube", source, scratch)
    for name in DIRECT3D:
        for folder in ("direct3d", "classicube"):
            shutil.copy(args.direct3d / name, output / folder)
    # The same text every time: words of a fixed sequence, which compress about as well as prose.
    chosen = random.Random(1)
    words = ["".join(chosen.choices("etaoinshrdlucmfwypvbgkjqxz", k=chosen.randint(2, 10))) for _ in range(20000)]
    with (output / "corpus.txt").open("w") as corpus:
        for _ in range(400000):
            corpus.write(" ".join(chosen.choices(words, k=12)) + os.linesep)


if __name__ == "__main__":
    main()
