#!/usr/bin/env python3
import argparse
import atexit
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import shutil
import subprocess
import tempfile


SOURCES = ("address", "address_map", "heap", "kernel", "local", "memory", "splay", "tables", "unwind")


def main():
    parser = argparse.ArgumentParser(description="Build the guest RTL component")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    objects = output / "objects"
    objects.mkdir(parents=True, exist_ok=True)
    # The tools' temporary files go to a directory of their own, removed on exit, so none of them stays in the output.
    output.mkdir(parents=True, exist_ok=True)
    scratch = tempfile.mkdtemp(prefix=".tmp-", dir=output)
    atexit.register(shutil.rmtree, scratch, True)
    env = dict(os.environ, TMPDIR=scratch, TMP=scratch, TEMP=scratch)
    repo = Path(__file__).resolve().parents[1]
    root = repo / "native/guest/raven-rtl"
    if not shutil.which("x86_64-w64-mingw32-gcc"):
        raise RuntimeError("required RTL build tool is missing: x86_64-w64-mingw32-gcc")

    def run(command):
        result = subprocess.run(command, env=env, capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(result.stderr or "RTL build command failed")

    def compile_object(name):
        run(["x86_64-w64-mingw32-gcc", "-c", "-O2", "-ffreestanding", "-ffunction-sections", "-fdata-sections", "-mcx16", "-D_NTSYSTEM_",
             f"-ffile-prefix-map={repo}=raven", "-I" + str(root), str(root / (name + ".c")), "-o", str(objects / (name + ".o"))])

    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(compile_object, SOURCES))
    # The runtime's own exports of ntdll, which no import library of the tool chain names.
    run(["x86_64-w64-mingw32-dlltool", "-d", str(root / "ntdll-runtime.def"), "-l", str(objects / "libntdll-runtime.a")])
    run(["x86_64-w64-mingw32-gcc", "-shared", "-nostdlib", "-Wl,--exclude-all-symbols,--gc-sections,--entry,0,--image-base,0x1a1000000",
         "-Wl,--out-implib," + str(output / "raven-rtl.lib"), "-o", str(output / "raven-rtl.dll"),
         *[str(objects / (name + ".o")) for name in SOURCES], str(root / "raven-rtl.def"), str(objects / "libntdll-runtime.a"), "-lntdll", "-lgcc"])
    print(output / "raven-rtl.dll")


if __name__ == "__main__":
    main()
