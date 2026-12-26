#!/usr/bin/env python3
"""Build Microsoft's C++ standard library (the STL, Apache-2.0 with LLVM exceptions) from its public source on a Windows host.

The five libraries programs of Visual C++ 2015 and later load, msvcp140.dll and its satellites, come from the pinned commit unmodified, with
upstream's own CMake build, which needs Visual Studio's compiler; nothing else of the build is kept, Visual Studio's libraries least of all.
msvcp120.dll, for programs of Visual C++ 2013, comes from the same commit with the changes OLDER_CHANGES names, stands on msvcr120.dll, and has
what the newer library dropped from native/guest/raven-cxx. concrt140.dll, the Concurrency Runtime, whose source is not public, is Raven's own
(native/guest/raven-concrt), built over the compiler's headers.
Beside them go the programs of Raven's tests, built with the same compiler against the libraries as programs ship, and upstream's license
and notices. provenance.json says how each file was made.

usage: provision-cxx.py --arch x64|x86 --output DIRECTORY
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

REPOSITORY = "https://github.com/microsoft/STL.git"
TAG = "vs-2022-17.14"
COMMIT = "1f6e5b16ec02216665624c1e762f3732605cf2b4"
# The build's targets and the library each makes, once its suffix for builds beside the installed ones is left out.
LIBRARIES = {"msvcp": "msvcp140.dll", "msvcp_1": "msvcp140_1.dll", "msvcp_2": "msvcp140_2.dll", "msvcp_atomic_wait": "msvcp140_atomic_wait.dll",
             "msvcp_codecvt_ids": "msvcp140_codecvt_ids.dll"}
FOLDERS = {"x64": "amd64", "x86": "i386"}
ROOT = Path(__file__).resolve().parents[1]
OLDER_PARTS = ROOT / "native/guest/raven-cxx"
CONCURRENCY_PARTS = ROOT / "native/guest/raven-concrt"
CLIENTS = {"cxx-library": "c++20", "concurrency": "c++17"}

# Files of the library an older version has no use for: what it exports itself with other arguments, or what newer programs alone ask for.
OLDER_LEFT_OUT = {"cond", "cthread", "mutex", "xnotify", "excptptr", "pplerror", "ppltasks", "taskscheduler", "filesys", "uncaught_exceptions", "dllmain",
                  "vector_algorithms"}
# Each change is made in every file of its pattern and must be there as often as said; None is any number but zero.
OLDER_CHANGES = [
    # The C runtime's conversion state was an int, and the names of the locale's classes say so.
    ("inc/cwchar", r"(?m)^(using _Mbstatet = mbstate_t;|using _CSTD _Mbstatet;|_EXPORT_STD using _CSTD mbstate_t;)$", "", 3),
    ("inc/cstdio", r"(?m)^using _CSTD _Mbstatet;$", "", 1),
    ("inc/cuchar", r"(?m)^_EXPORT_STD using _CSTD mbstate_t;$", "", 1),
    ("*/*", r"(_CSTD )?\b(_Mbstatet|mbstate_t)\b", "raven_state", None),
    # A locale was its pointer alone.
    ("inc/xlocale", r"class locale : public _Locbase<int>, public _Crt_new_delete \{", "class locale : public _Locbase<int> {", 1),
    # Both functions exist under these names in the older library, and return something else.
    ("*/*", r"\b_Syserror_map\b", "_Syserror_text", None),
    ("*/*", r"\b_Winerror_map\b", "_Winerror_code", None),
    ("*/*", r"\b_Future_error_map\b", "_Future_error_text", None),
    # A member that programs may call: it was told how many zeros to put before the point, after it and at the end of the digits.
    ("inc/xlocnum", r"(?s)    _OutIt __CLRCALL_OR_CDECL _Fput\(.*?\n    \}\n", """    _OutIt __CLRCALL_OR_CDECL _Fput(_OutIt _Dest, ios_base& _Iosbase, _Elem _Fill, const char* _Buf,
        size_t _Before, size_t _After, size_t _Trailing, size_t _Count) const {
        const string _Digits(_Buf, _Count);
        size_t _End = _Digits.find_first_of("eEpP");
        _End        = _End == string::npos ? _Count : _End;
        size_t _Point = _Digits.find(_CSTD localeconv()->decimal_point[0]);
        _Point        = _Point == string::npos ? _End : _Point;
        string _Whole = _Digits.substr(0, _Point) + string(_Before, '0');
        if (_Point < _End) {
            _Whole += _Digits[_Point] + string(_After, '0') + _Digits.substr(_Point + 1, _End - _Point - 1);
        }
        _Whole += string(_Trailing, '0') + _Digits.substr(_End);
        return _Fput_v3(_Dest, _Iosbase, _Fill, _Whole.c_str(), _Whole.size(), true);
    }
""", 1),
    # What cannot be read left the program's variable as it was.
    ("inc/xlocnum", r"        _Adl_verify_range\(_First, _Last\);\n(?=        (char _Ac|if \(_Iosbase))", """        _Adl_verify_range(_First, _Last);
        const auto _Kept = _Val;
""", 9),
    ("inc/xlocnum", r"        if \(_First == _Last\) \{\n            _State \|= ios_base::eofbit;", """        if (_State & ios_base::failbit) {
            _Val = _Kept;
        }

        if (_First == _Last) {
            _State |= ios_base::eofbit;""", 9),
    ("inc/xlocnum", r"        unsigned long _Tmp;", "        unsigned long _Tmp = _Val;", 1),
    ("inc/xlocnum", r"        double _Result;", "        double _Result = static_cast<double>(_Val);", 1),
    ("inc/istream", r"            long _Lval;", "            long _Lval = _Val;", 1),
    ("inc/istream", r"\n                _Val = (SHRT|INT)_(MIN|MAX);", "", 2),
    ("inc/xlocnum", r"#include <cfloat>", "#include <cerrno>\n#include <cfloat>", 1),
    # A float was read as a double, and one too large or too small for it failed.
    ("inc/xlocnum", r"    float _Val = _CSTD strtof\(_Str, _Endptr\);\n    \*_Perr     = _Errno_ref;", """    const double _Wide = _CSTD strtod(_Str, _Endptr);
    float _Val         = static_cast<float>(_Wide);
    if (_Errno_ref == 0 && _Wide != 0 && (_Val == 0 || (_CSTD fabs(_Wide) <= DBL_MAX && _CSTD fabs(_Val) > FLT_MAX))) {
        _Errno_ref = ERANGE;
    }
    *_Perr     = _Errno_ref;""", 1),
    # There were no hexadecimal numbers with a point.
    ("inc/xlocnum", r"if \(\*_First == _Atoms\[_Offset_lower_x\] \|\| \*_First == _Atoms\[_Offset_upper_x\]\) \{ // 0x or 0X\n                _Parse_hex", """if constexpr (false) {
                _Parse_hex""", 1),
    # A precision of none asks for the usual one, but in the form with a fixed point. A large number in that form was divided until it fitted
    # in 35 digits and written with the zeros left out, and a small one the other way.
    ("inc/xlocnum", r"const streamsize _Precision = _Is_hex \? -1 : _Iosbase.precision\(\); // precision setting", """streamsize _Precision = _Is_hex ? -1 : !_Is_fixed && _Iosbase.precision() == 0 ? 6 : _Iosbase.precision();
        size_t _Before = 0, _After = 0;
        if (_Is_fixed) {
            for (; 1e35 <= _CSTD fabs(_Val) && _Before < 5000; _Before += 10) {
                _Val /= 1e10;
            }
            for (; 10 <= _Precision && _Val != 0 && _CSTD fabs(_Val) <= 1e-35 && _After < 5000; _After += 10) {
                _Val *= 1e10;
                _Precision -= 10;
            }
        }""", 2),
    ("inc/xlocnum", r"        return _Fput_v3\(_Dest, _Iosbase, _Fill, _Buf\.c_str\(\), _Ngen, _Is_finite\);", """        if (_Is_finite && (_Before || _After)) {
            return _Fput(_Dest, _Iosbase, _Fill, _Buf.c_str(), _Before, _After, 0, _Ngen);
        }

        return _Fput_v3(_Dest, _Iosbase, _Fill, _Buf.c_str(), _Ngen, _Is_finite);""", 2),
    # The most bytes of a character were said to be those of any code page.
    ("inc/xlocale", r"return static_cast<int>\(_Cvt\._Mbcurmax\);", "return 5;", 2),
    # The C runtime could not refuse to open a file that is there.
    ("src/fiopen.cpp", r"(?<=[wb+])x(?=\")", "", 12),
    ("src/fiopen.cpp", r"        if \(\(fp = _Xfsopen\(filename, n, prot\)\) == nullptr\) \{", """        if ((mode & ios_base::_Noreplace) && (fp = _Xfsopen(filename, 0, prot)) != nullptr) {
            fclose(fp);
            return nullptr;
        }

        if ((fp = _Xfsopen(filename, n, prot)) == nullptr) {""", 1),
]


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
