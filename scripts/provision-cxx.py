#!/usr/bin/env python3
"""Build Microsoft's C++ standard library (the STL, Apache-2.0 with LLVM exceptions) from its public source on a Windows host.

The five libraries programs of Visual C++ 2015 and later load, msvcp140.dll and its satellites, come from the pinned commit unmodified, with
upstream's own CMake build, which needs Visual Studio's compiler; nothing else of the build is kept, Visual Studio's libraries least of all.
msvcp120.dll, msvcp110.dll, msvcp100.dll, msvcp90.dll and msvcp80.dll, for programs of Visual C++ 2013 to 2005, come from the same commit with the changes
the lists of CHANGES name, stand on the C runtime of their version, and have what the newer library dropped from
native/guest/raven-cxx. concrt140.dll, the Concurrency Runtime, whose source is not public, is Raven's own (native/guest/raven-concrt), built
over the compiler's headers.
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
CLIENTS = {"cxx-library": "c++20", "concurrency": "c++17", "older-agents": "c++17"}

# The versions built from the changed source, the newest first, and the functions of its C runtime that the ones before do not have.
OLDER_VERSIONS = (120, 110, 100, 90, 80)
OLDER_CLIENTS = {120: "cxx-2013", 110: "cxx-2012", 100: "cxx-2010", 90: "cxx-2008", 80: "cxx-2005"}
LATER_FUNCTIONS = {110: {"_dclass", "_ldclass", "copysign", "copysignf", "strtof"},
                   100: {"_W_Getdays", "_W_Getmonths", "_W_Gettnames", "_Wcsftime", "___lc_locale_name_func", "_libm_sse2_log_precise",
                         "_libm_sse2_sqrt_precise"}}
# What the older runtimes alone are asked for: up to 2010, and up to 2008, whose library had the complex numbers itself.
OLDEST_FUNCTIONS = {100: {"any": ["___lc_handle_func"]},
                    90: {"any": ["atan2", "cos", "exp", "pow", "sin", "tan", "_hypot", "_hypotf", "_logb"],
                         "x64": ["atan2f", "cosf", "expf", "powf", "sinf", "tanf"], "x86": ["_CIatan2"]}}

# Files of the library an older version has no use for: what it exports itself with other arguments, or what newer programs alone ask for.
OLDER_LEFT_OUT = {"cond", "cthread", "mutex", "xnotify", "excptptr", "pplerror", "ppltasks", "taskscheduler", "filesys", "uncaught_exceptions", "dllmain",
                  "vector_algorithms"}
# Threads, futures and folders came with later versions, so neither the library nor Raven's own files bring them to that of 2008.
OLDEST_LEFT_OUT = {"future", "agents", "concurrency", "files"}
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

# Up to 2012 a stream was tested through a pointer.
CHANGES_2012 = [
    ("inc/xiosbase", r"explicit __CLR_OR_THIS_CALL operator bool\(\) const noexcept /\* strengthened \*/ \{\n        return !fail\(\);",
     "__CLR_OR_THIS_CALL operator void*() const noexcept /* strengthened */ {\n        return fail() ? nullptr : const_cast<ios_base*>(this);", 1),
    # The text of a stream's failure was the message alone.
    ("inc/xiosbase", r"(        explicit failure\(const (?:string&|char\*) _Message, [^\n]*\n            : system_error\(_Errcode, _Message\)) \{\}",
     r"\g<1> {\n            static_cast<runtime_error&>(*this) = runtime_error(_Message);\n        }", 2),
    # There were no hexadecimal numbers but whole ones.
    ("src/xstopfx.cpp", r"isxdigit\(static_cast<unsigned char>\(\*s1\)\)", "false", 1),
]

# What the library of 2010 had besides: facets that count their own references, a lock in every stream buffer, streams without a hidden word
# before their common part, and locales known by the number of their language.
CHANGES_2010 = [
    ("inc/xfacet", r"(?s)extern \"C\+\+\" class _CRTIMP2_PURE_IMPORT _Facet_base \{.*?_Facet_Register\(_Facet_base\*\);\n#endif[^\n]*\n", "", 1),
    ("inc/xlocale", r"class _CRTIMP2_PURE_IMPORT facet : public _Facet_base, public _Crt_new_delete \{",
     "class _CRTIMP2_PURE_IMPORT facet : public _Crt_new_delete {", 1),
    ("inc/xlocale", r"_Incref\(\) noexcept override", "_Incref() noexcept", 1),
    ("inc/xlocale", r"_Facet_base\* __CLR_OR_THIS_CALL _Decref\(\) noexcept override", "facet* __CLR_OR_THIS_CALL _Decref() noexcept", 1),
    ("inc/xlocale", r"    protected:\n(        explicit __CLR_OR_THIS_CALL facet\(size_t _Initrefs = 0\)(?s:.*?)\{\}\n)\n"
     r"        __CLR_OR_THIS_CALL ~facet\(\) noexcept override \{\}\n",
     r"""    protected:
\g<1>
    public:
        virtual __CLR_OR_THIS_CALL ~facet() noexcept {}
""", 1),
    ("inc/xlocale", r"template <class _Facet>\nstruct _Facetptr \{", """using _Facet_base = locale::facet;
extern "C++" void __CLRCALL_OR_CDECL _Facet_Register(_Facet_base*);

template <class _Facet>
struct _Facetptr {""", 1),
    ("inc/xlocale", r"_Init\(bool _Do_incref = false\); // initialize locale", """_Init(bool _Do_incref); // initialize locale
    static _MRTIMP2_PURE _Locimp* __CLRCALL_PURE_OR_CDECL _Init();""", 1),
    # What a locale is made with was in the header, and so in the programs.
    ("inc/xlocale", r"locale\(\) noexcept : _Ptr\(_Init\(true\)\) \{\}", "locale() noexcept : _Ptr(_Init()) {\n        _Ptr->_Incref();\n    }", 1),
    ("inc/xlocale", r"_Locimp::_New_Locimp\(\)", "new _Locimp(false)", 2),
    ("inc/xlocale", r"_Locimp::_New_Locimp\((\*_\w+(?:\._Ptr)?)\)", r"new _Locimp(\g<1>)", 5),
    ("inc/xlocale", r"_Xbad_alloc\(\);", "_THROW(bad_alloc{});", 4),
    ("inc/xlocnum", r"_Xbad_alloc\(\);", "_THROW(bad_alloc{});", 1),
    ("inc/sstream", r"_Xbad_alloc\(\);", "_THROW(bad_alloc{});", 1),
    ("src/locale0.cpp", r"(?<=    )_Xbad_alloc\(\);", "_THROW(bad_alloc{});", 1),
    # Numbers were read by the C runtime, whose error came back as it was.
    ("inc/xlocnum", r"(?s)    if \(_Errno_ref == 0 && _Wide != 0.*?\n    \}\n", "", 1),
    ("src/xxstod.hpp", r"(?s)\{ // convert string to FTYPE.*\Z", """{ // convert string to FTYPE, with checking
    const int before = errno;
    errno = 0;
    double value;
    if constexpr (sizeof(CTYPE) == 1) {
        value = _CSTD strtod(reinterpret_cast<const char*>(s), reinterpret_cast<char**>(endptr));
    } else {
        value = _CSTD wcstod(reinterpret_cast<const wchar_t*>(s), reinterpret_cast<wchar_t**>(endptr));
    }
    if (perr != nullptr) {
        *perr = errno;
    }
    errno = before;
    for (; pten > 0; --pten) {
        value *= 10;
    }
    for (; pten < 0; ++pten) {
        value /= 10;
    }
    return static_cast<FTYPE>(value);
}
""", 1),
    # Every category told the C runtime's text of an error and left the error in itself.
    ("inc/system_error", r"return _Syserror_text\(_Errcode\);", "return _CSTD strerror(_Errcode);", 2),
    ("inc/system_error", r"(?s)        const _System_error_message _Msg\(.*?\n        \}\n    \}\n\n    _NODISCARD error_condition default_error_condition"
     r"\(int _Errval\).*?\n    \}\n(?=\};)", "        return _CSTD strerror(_Errcode);\n    }\n", 1),
    ("*/*", r"#pragma vtordisp\(push, 2\)", "#pragma vtordisp(push, 0)", 3),
    ("inc/streambuf", r"extern \"C\+\+\" template <class _Elem, class _Traits>\nclass basic_streambuf \{", """extern "C++" class _CRTIMP2_PURE_IMPORT _Mutex { // the lock of a stream buffer
public:
    __CLR_OR_THIS_CALL _Mutex(_Uninitialized) {}
    __CLR_OR_THIS_CALL _Mutex() {
        _Mutex_ctor(this);
    }
    __CLR_OR_THIS_CALL ~_Mutex() {
        _Mutex_dtor(this);
    }
    void __CLR_OR_THIS_CALL _Lock() {
        _Mutex_Lock(this);
    }
    void __CLR_OR_THIS_CALL _Unlock() {
        _Mutex_Unlock(this);
    }

    _Mutex(const _Mutex&)            = delete;
    _Mutex& operator=(const _Mutex&) = delete;

private:
    static void __CLRCALL_PURE_OR_CDECL _Mutex_ctor(_Mutex*);
    static void __CLRCALL_PURE_OR_CDECL _Mutex_dtor(_Mutex*);
    static void __CLRCALL_PURE_OR_CDECL _Mutex_Lock(_Mutex*);
    static void __CLRCALL_PURE_OR_CDECL _Mutex_Unlock(_Mutex*);

    void* _Mtx;
};

extern "C++" template <class _Elem, class _Traits>
class basic_streambuf {""", 1),
    ("inc/streambuf", r"basic_streambuf\(_Uninitialized\) noexcept \{\}", "basic_streambuf(_Uninitialized) noexcept : _Mylock(_Noinit) {}", 1),
    ("inc/streambuf", r"_Lock\(\) \{\} //[^\n]*", "_Lock() {\n        _Mylock._Lock();\n    }", 1),
    ("inc/streambuf", r"_Unlock\(\) \{\} //[^\n]*", "_Unlock() {\n        _Mylock._Unlock();\n    }", 1),
    ("inc/streambuf", r"private:\n    _Elem\* _Gfirst\{\};", "private:\n    _Mutex _Mylock;\n    _Elem* _Gfirst{};", 1),
    # The state was only looked at to tell a length.
    ("inc/xlocale", r"(\bint __CLR_OR_THIS_CALL (?:do_)?length\(\s*)(_Statype|raven_state)&", r"\g<1>const \g<2>&", 12),
    ("inc/codecvt", r"(\bint __CLR_OR_THIS_CALL do_length\(\s*)_Statype&", r"\g<1>const _Statype&", 3),
    ("inc/*", r"(friend int _Codecvt_do_length<>\(const \w+&, )(_Statype|raven_state)&", r"\g<1>const \g<2>&", 5),
    ("inc/xlocale", r"(const _CvtTy& _Cvt, )_Statype& _State(, const _Byte\* _First1, const _Byte\* _Last1, size_t _Count\) \{\n)",
     r"\g<1>const _Statype& _Given\g<2>    _Statype _State = _Given;\n", 1),
    ("inc/xlocale", r"(const auto _Old_first1 = _First1;\n)(\n        for \(; _Count > 0u && _First1 != _Last1; --_Count\) \{\n            wchar_t _Ch;\n"
     r"[^\n]*)&_State, ", r"\g<1>        raven_state _Mystate = _State;\n\g<2>&_Mystate, ", 2),
    # The length told was that of the converted text.
    ("inc/xlocale", r"(?s)const auto _Old_first1 = _First1;(\n        raven_state _Mystate.{0,700}?_First1 \+= _Bytes;\n        \}\n\n        return "
     r"static_cast<int>\(\(_STD min\)\()_First1 - _Old_first1, ptrdiff_t\{INT_MAX\}\)\);",
     r"const size_t _Most = _Count;\g<1>_Most - _Count, size_t{INT_MAX}));", 2),
    ("src/locale0.cpp", r"#include <xfacet>", "#include <xlocale>", 1),
    ("inc/xlocale", r"return _Cvt\._Mbcurmax == 1u?;", "return 1;", 2),
    # Names of days and months in wide characters were made of the narrow ones.
    ("inc/xlocinfo", r"(?s)    _Timevec __CLR_OR_THIS_CALL _W_Gettnames\(\) const \{.*?(?=    _Locinfo\(const _Locinfo&\) )", "", 1),
    ("inc/xlocinfo", r"(?m)^    _Yarn<wchar_t> _W_(Days|Months);[^\n]*\n", "", 2),
    ("inc/xloctime", r"(?s)        if constexpr \(is_same_v<_Elem2, wchar_t>\) \{.*?\} else \{\n(.*?)        \}\n", r"\g<1>", 1),
    ("inc/xloctime", r"_Lobj\._W_Gettnames\(\)", "_Lobj._Gettnames()", 2),
    # What is known of a locale: the number of its language and its code page.
    ("inc/__msvc_xlocinfo_types.hpp", r"(?s)struct _Collvec \{.*?struct _Cvtvec \{(.*?\n)\};\n", r"""struct _Collvec {
    unsigned long _Hand;
    unsigned int _Page;
};

struct _Ctypevec {
    unsigned long _Hand;
    unsigned int _Page;
    const short* _Table;
    int _Delfl;
};

struct _Cvtvec {
    unsigned long _Hand;
    unsigned int _Page;
};

struct raven_format_page {\g<1>};

__declspec(dllimport) unsigned long* __cdecl ___lc_handle_func(void);
const wchar_t* __cdecl raven_locale_name(unsigned long);
int __cdecl raven_character_size(unsigned int);
""", 1),
    ("inc/format", r"\b_Cvtvec\b", "raven_format_page", 2),
    ("src/format.cpp", r"\b_Cvtvec\b", "raven_format_page", 1),
    ("inc/format", r"(?s)wchar_t _Wide;\n        raven_state _St\{\};\n(        const auto _Len[^\n]*\n        const int _Result = )_Mbrtowc\(&_Wide, _First, _Len, &_St, &_Cvt\);",
     r"""const unsigned char _Lead = static_cast<unsigned char>(*_First);
\g<1>_Cvt._Mbcurmax == 1 || !(_Cvt._Isleadbyte[_Lead >> 3] & (1 << (_Lead & 7))) ? 1 : _Len > 1 ? 2 : -1;""", 1),
    ("inc/*", r"_CSTD free\(_(Coll|Ctype)\._LocaleName\);", "", 5),
    ("src/*", r"(?s) +(coll|ctype)\._LocaleName += ___lc_locale_name_func\(\)\[LC_COLLATE\];.*?\n    \}\n",
     r"    \g<1>._Hand = ___lc_handle_func()[LC_COLLATE];\n", 2),
    ("src/xwctomb.cpp", r"(?s)    _Cvt\._Mbcurmax  = .*?(?=    return _Cvt;)", "    _Cvt._Hand      = ___lc_handle_func()[LC_CTYPE];\n\n", 1),
    ("src/*", r"___lc_locale_name_func\(\)\[(\w+)\]", r"raven_locale_name(___lc_handle_func()[\g<1>])", 7),
    ("src/*", r"(ploc|_Ctype)->_LocaleName", r"raven_locale_name(\g<1>->_Hand)", 10),
    ("src/*", r"ploc->_Isclocale", "ploc->_Hand == 0", 2),
    ("src/*", r"ploc->_Mbcurmax", "raven_character_size(ploc->_Page)", 2),
    ("src/xmbtowc.cpp", r"ploc->_Isleadbyte\[ch >> 3\] & \(1u << \(ch & 7u\)\)", "IsDBCSLeadByteEx(ploc->_Page, ch)", 1),
    # Members that programs may have in tables of their own.
    ("inc/xloctime", r"(?=    ios_base::iostate __CLRCALL_OR_CDECL _Getint\()", """    int __CLRCALL_OR_CDECL _Getint(_InIt& _First, _InIt& _Last, int _Lo, int _Hi, int& _Val) const {
        return _Getint(_First, _Last, _Lo, _Hi, _Val, _STD use_facet<_Ctype>(locale::classic()));
    }

""", 1),
    ("inc/xlocnum", r"(?=    int __CLRCALL_OR_CDECL _Getifld\()", """    int __CLRCALL_OR_CDECL _Hexdig(_Elem _Ch, _Elem _Zero, _Elem _Lower, _Elem _Upper) const {
        return _Zero <= _Ch && _Ch <= _Zero + 9     ? _Ch - _Zero
             : _Lower <= _Ch && _Ch <= _Lower + 5 ? _Ch - _Lower + 10
             : _Upper <= _Ch && _Ch <= _Upper + 5 ? _Ch - _Upper + 10
                                                  : -1;
    }

""", 1),
    ("inc/xlocnum", r"(?=    _OutIt __CLRCALL_OR_CDECL _Rep\()", """    _OutIt __CLRCALL_OR_CDECL _Putc(_OutIt _Dest, const char* _Text, size_t _Count) const {
        const auto _Cvt = _Locinfo()._Getcvt();
        for (; _Count; --_Count, ++_Text) {
            *_Dest++ = _Maklocchr(*_Text, static_cast<_Elem*>(nullptr), _Cvt);
        }
        return _Dest;
    }

    _OutIt __CLRCALL_OR_CDECL _Putgrouped(_OutIt _Dest, const char* _Text, size_t _Count, _Elem _Separator) const {
        const auto _Cvt = _Locinfo()._Getcvt();
        for (; _Count; --_Count, ++_Text) {
            *_Dest++ = *_Text == ',' ? _Separator : _Maklocchr(*_Text, static_cast<_Elem*>(nullptr), _Cvt);
        }
        return _Dest;
    }

""", 1),
]


# Visual C++ 2008 kept whole strings, files and locales in the library, and its strings began with their allocator.
CHANGES_2008 = [
    ("inc/xstring", r"(    _Compressed_pair<_Alty, _Scary_val> _Mypair;)", "    char _Raven_allocator{};\n\\g<1>", 1),
    # The runtime's description of a language had no wide texts yet.
    ("inc/xlocmon", r"if constexpr \(is_same_v<_Elem, wchar_t>\) \{\n( +_Currencysign)", r"if constexpr (false) {\n\g<1>", 1),
    ("inc/xlocnum", r"if constexpr \(is_same_v<_Elem, wchar_t>\) \{\n( +_Dp )", r"if constexpr (false) {\n\g<1>", 1),
    ("src/xwstoxfl.cpp", r"localeconv\(\)->_W_decimal_point\[0\]", "static_cast<unsigned char>(localeconv()->decimal_point[0])", 1),
    # A stream at its end stayed there when a character was put back, and a move cleared the state of one that had failed without moving it.
    ("inc/istream", r"(?s)(basic_istream& __CLR_OR_THIS_CALL seekg\([^\n]*\n.*?) *ios_base::iostate _Oldstate = [^\n]*\n[^\n]*clear\([^\n]*\n[^\n]*sentry[^\n]*\n(.*?)        _Myios::setstate\(_State\);",
     r"""\g<1>\g<2>        if (_State) {
            _Myios::setstate(_State);
        } else {
            _Myios::clear();
        }""", 2),
    ("inc/istream", r"        _Myios::clear\(_Oldstate & ~ios_base::eofbit\);\n(        const sentry _Ok\(\*this, true\);\n\n        if \(_Ok\))", r"\g<1>", 2),
    ("inc/istream", r"((?:tellg|sync)\(\) \{[^\n]*\n)        const sentry _Ok\(\*this, true\);\n", r"\g<1>", 2),
    # A file that must not be there yet was only looked for when it was also to be read.
    ("src/fiopen.cpp", r"\(mode & ios_base::_Noreplace\) && \(fp", "(mode & ios_base::_Noreplace) && (mode & ios_base::in) && (fp", 1),
    # Programs of the time freed the memory of strings by themselves.
    ("inc/xmemory", r"_Bytes >= _Big_allocation_threshold", "false", 4),
    ("inc/iosfwd", r"_EXPORT_STD using streamoff  = long long;\n_EXPORT_STD using streamsize = long long;", """#ifdef _WIN64
using streamoff  = long long;
using streamsize = long long;
#else
using streamoff  = long;
using streamsize = int;
#endif""", 1),
    # The errors held their texts in strings.
    ("inc/stdexcept", r"(class _NODISCARD (?:logic|runtime)_error : public exception \{[^\n]*\npublic:\n    using _Mybase = exception;\n\n)"
     r"(    explicit \w+\(const string& _Message\)) : _Mybase\(_Message\.c_str\(\)\) \{\}\n\n(    explicit \w+\(const char\* _Message\)) : _Mybase\(_Message\) \{\}\n",
     r"""\g<1>\g<2> : _Str(_Message) {}

\g<3> : _Str(_Message) {}

    _NODISCARD const char* what() const noexcept override {
        return _Str.c_str();
    }

private:
    string _Str;

public:
""", 2),
    ("inc/xiosbase", r"(?s)class _NODISCARD failure : public system_error \{.*?(?=#if !_HAS_EXCEPTIONS)", """class _NODISCARD failure : public runtime_error {
    public:
        explicit failure(const string& _Message) : runtime_error(_Message) {}

""", 1),
    # A stream buffer locked itself, and only itself, and knew the room a program had for what it read.
    ("inc/streambuf", r"virtual void __CLR_OR_THIS_CALL _(Lock|Unlock)\(\)", r"void __CLR_OR_THIS_CALL _\g<1>()", 2),
    ("inc/streambuf", r"virtual streamsize __CLR_OR_THIS_CALL xsgetn\(_Elem\* _Ptr, streamsize _Count\) \{[^\n]*\n",
     """virtual streamsize __CLR_OR_THIS_CALL xsgetn(_Elem* _Ptr, streamsize _Count) {
        return _Xsgetn_s(_Ptr, static_cast<size_t>(-1), _Count);
    }

    virtual streamsize __CLR_OR_THIS_CALL _Xsgetn_s(_Elem* _Ptr, size_t _Room, streamsize _Count) {
        if (0 < _Count && _Room < static_cast<size_t>(_Count)) {
            _CSTD _invalid_parameter_noinfo_noreturn();
        }

""", 1),
    ("inc/streambuf", r"(    streamsize __CLR_OR_THIS_CALL sgetn\(_Elem\* _Ptr,)", r"""    streamsize __CLR_OR_THIS_CALL _Sgetn_s(_Elem* _Ptr, size_t _Room, streamsize _Count) {
        return _Xsgetn_s(_Ptr, _Room, _Count);
    }

\g<1>""", 1),
    ("inc/__msvc_filebuf.hpp", r"(?s)    void __CLR_OR_THIS_CALL _Lock\(\) override \{.*?(?=#if _HAS_CXX23)", "", 1),
    ("inc/__msvc_filebuf.hpp", r"(?s)    streamsize __CLR_OR_THIS_CALL xsgetn\(_Elem\* _Ptr, streamsize _Count\) override \{.*?\n    \}\n\n"
     r"    streamsize __CLR_OR_THIS_CALL xsputn\(.*?\n    \}\n", "", 1),
    ("inc/__msvc_filebuf.hpp", r"            _STD swap\(_Set_eback, _Right\._Set_eback\);\n            _STD swap\(_Set_egptr, _Right\._Set_egptr\);\n", "", 1),
    # A letter put back was read from pointers of the buffer's own, so those of the file waited unchanged.
    ("inc/__msvc_filebuf.hpp", r"(?s)    void _Reset_back\(\) noexcept \{.*?(?=\};\n\n_EXPORT_STD template <class _Elem, class _Traits>\nvoid swap\()", """    void _Connect() noexcept { // read and write in the buffer of the C stream
        _Elem** _Pb = nullptr;
        _Elem** _Pn = nullptr;
        int* _Nr    = nullptr;
        ::_get_stream_buffer_pointers(_Myfile, reinterpret_cast<char***>(&_Pb), reinterpret_cast<char***>(&_Pn), &_Nr);
        _Mysb::_Init(_Pb, _Pn, _Nr, _Pb, _Pn, _Nr);
    }

    void _Reset_back() noexcept { // restore buffer after putback
        if (_Mysb::eback() == &_Mychar) {
            _Mysb::_Init();
            if (sizeof(_Elem) == 1 && !_Pcvt && _Myfile) {
                _Connect();
            }
        }
    }

    void _Set_back() noexcept { // set up putback area
        if (_Mysb::eback() != &_Mychar) {
            _Mysb::_Init();
        }
        _Mysb::setg(&_Mychar, &_Mychar, &_Mychar + 1);
    }
""", 1),
    ("inc/__msvc_filebuf.hpp", r"    void _Initcvt\(const _Cvt& _Newcvt\) noexcept \{", r"""    void _Initcvt(_Cvt* _Newcvt) {
        _Initcvt(*_Newcvt);
    }

\g<0>""", 1),
    ("inc/__msvc_filebuf.hpp", r"(?s)off_type _Off = static_cast<off_type>\(_Pos\);(.*?)return pos_type\{_State, _Off\};",
     r"fpos_t _Off = static_cast<off_type>(_Pos);\g<1>return pos_type{_State, _Off};", 1),
    ("inc/istream", r"(?s)(    basic_istream& __CLR_OR_THIS_CALL )read(\(_Elem\* _Str, )(streamsize _Count\) \{)[^\n]*(\n.*?)rdbuf\(\)->sgetn\(_Str, _Count\)"
     r"(.*?\n    \}\n)", r"""\g<1>read\g<2>\g<3>
        return _Read_s(_Str, static_cast<size_t>(-1), _Count);
    }

\g<1>_Read_s\g<2>size_t _Room, \g<3>\g<4>rdbuf()->_Sgetn_s(_Str, _Room, _Count)\g<5>""", 1),
    ("inc/istream", r"(?s)(    streamsize __CLR_OR_THIS_CALL )readsome(\(_Elem\* _Str, )(streamsize _Count\) \{)(.*?)            read\(_Str, ",
     r"""\g<1>readsome\g<2>\g<3>
        return _Readsome_s(_Str, static_cast<size_t>(-1), _Count);
    }

\g<1>_Readsome_s\g<2>size_t _Room, \g<3>\g<4>            _Read_s(_Str, _Room, """, 1),
    # Letters were converted into a room of a known size as well.
    ("inc/xlocale", r"(    virtual (?:char|_Elem) __CLR_OR_THIS_CALL do_narrow\(_Elem _Ch, char(?: _Dflt)?\) const \{)",
     r"""    virtual const char* __CLR_OR_THIS_CALL _Do_widen_s(const char* _First, const char* _Last, _Elem* _Dest, size_t _Room) const {
        if (_Room < static_cast<size_t>(_Last - _First)) {
            _CSTD _invalid_parameter_noinfo_noreturn();
        }

        return do_widen(_First, _Last, _Dest);
    }

\g<1>""", 4),
    ("inc/xlocale", r"(?s)(    virtual const _Elem\* __CLR_OR_THIS_CALL do_narrow\(.*?\n    \}\n)", r"""\g<1>
    virtual const _Elem* __CLR_OR_THIS_CALL _Do_narrow_s(const _Elem* _First, const _Elem* _Last, char _Dflt, char* _Dest, size_t _Room) const {
        if (_Room < static_cast<size_t>(_Last - _First)) {
            _CSTD _invalid_parameter_noinfo_noreturn();
        }

        return do_narrow(_First, _Last, _Dflt, _Dest);
    }
""", 4),
    ("inc/xlocale", r"(    (?:char|_Elem) __CLR_OR_THIS_CALL narrow\(_Elem _Ch, char _Dflt = '\\0'\) const \{)",
     r"""    const char* __CLR_OR_THIS_CALL _Widen_s(const char* _First, const char* _Last, _Elem* _Dest, size_t _Room) const {
        return _Do_widen_s(_First, _Last, _Dest, _Room);
    }

    const _Elem* __CLR_OR_THIS_CALL _Narrow_s(const _Elem* _First, const _Elem* _Last, char _Dflt, char* _Dest, size_t _Room) const {
        return _Do_narrow_s(_First, _Last, _Dflt, _Dest, _Room);
    }

\g<1>""", 4),
    ("inc/xloctime", r"virtual (_InIt __CLR_OR_THIS_CALL do_get\()", r"\g<1>", 1),
    # The names of locales were strings.
    ("inc/xlocinfo", r"extern \"C\+\+\" class _CRTIMP2_PURE_IMPORT _Locinfo \{", """struct raven_text : string { // a text of a locale
    using string::string;
    using string::operator=;

    const char* _C_str() const noexcept {
        return c_str();
    }
    bool _Empty() const noexcept {
        return empty();
    }
};

extern "C++" class _CRTIMP2_PURE_IMPORT _Locinfo {""", 1),
    ("inc/xlocinfo", r"_Yarn<char> (_Days|_Months|_Oldlocname|_Newlocname);", r"raven_text \g<1>;", 4),
    ("inc/xlocinfo", r"    const char\* __CLR_OR_THIS_CALL _Getname\(\) const \{\n        return _Newlocname\._C_str\(\);",
     "    string __CLR_OR_THIS_CALL _Getname() const {\n        return _Newlocname;", 1),
    ("inc/xlocinfo", r"(    static void __CLRCALL_PURE_OR_CDECL _Locinfo_ctor\(_Locinfo\*, )const char\*\);\n", r"""\g<0>\g<1>const string& _Name) {
        _Locinfo_ctor(_This, _Name.c_str());
    }

    __CLR_OR_THIS_CALL _Locinfo(const string& _Name) : _Lock(_LOCK_LOCALE) {
        _Locinfo_ctor(this, _Name);
    }

""", 1),
    ("inc/xlocinfo", r"(_Locinfo_ctor\(_Locinfo\*)(, const string&)", r"\g<1> _This\g<2>", 1),
    ("inc/xlocale", r"_Yarn<char> _Name;", "raven_text _Name;", 1),
    ("inc/xlocale", r"_CSTD strcmp\(_Lobj\._Getname\(\), \"\*\"\)", "_Lobj._Getname().compare(\"*\")", 1),
    ("inc/strstream", r"class _CXX17_DEPRECATE_STRSTREAM strstreambuf :", "class OLDER_EXPORT strstreambuf :", 1),
    # Whole classes were exported, and the variables of some through functions too.
    ("inc/xlocale", r"(?m)^((?:_EXPORT_STD )?(?:extern \"C\+\+\" )?class )(locale : public _Locbase<int> \{)", r"\g<1>OLDER_EXPORT \g<2>", 1),
    ("inc/xlocale", r"static _MRTIMP2_PURE ", "static ", 7),
    *((name, r"_CRTIMP2_PURE_IMPORT static ", "OLDER_MEMBER static ", count) for name, count in
      (("inc/xlocnum", 1), ("inc/xlocmon", 4), ("inc/xlocmes", 1), ("inc/locale", 1))),
    ("inc/xlocmes", r"(struct|class) messages_base(\s)", r"\g<1> OLDER_EXPORT messages_base\g<2>", 1),
    ("inc/xlocmon", r"(struct|class) money_base(\s)", r"\g<1> OLDER_EXPORT money_base\g<2>", 1),
    ("inc/xlocale", r"(    __PURE_APPDOMAIN_GLOBAL static locale::id id;)", r"""\g<1>
    static locale::id& __cdecl _Id_func() {
        return id;
    }""", 7),
    ("inc/xlocale", r"(        __PURE_APPDOMAIN_GLOBAL static (?:int|_Locimp\*) (_Id_cnt|_Clocptr);)", r"""\g<1>
        static decltype(\g<2>)& __cdecl \g<2>_func() {
            return \g<2>;
        }""", 2),
    ("inc/xiosbase", r"(    __PURE_APPDOMAIN_GLOBAL static (?:int|bool) (_Index|_Sync);)", r"""\g<1>
    static decltype(\g<2>)& __cdecl \g<2>_func() {
        return \g<2>;
    }""", 2),
    # These files are compiled twice, for the letters of both names.
    *((f"src/{name}.cpp", r"\n_STD_END\n*\Z", f"\n__declspec(dllexport) {kind}& __cdecl _W{name[1:]}_func() {{\n    return {name};\n}}\n\n_STD_END\n", 1)
      for name, kind in (("wcin", "wistream"), ("wcout", "wostream"), ("wcerr", "wostream"), ("wclog", "wostream"))),
    # Complex numbers came from the library too, with what the headers of C had for them.
    ("inc/complex", r"(?m)^class (_Ctraits|complex)(<(?:float|double|long double)>)( [:{])", r"class OLDER_EXPORT \g<1>\g<2>\g<3>", 6),
    ("inc/complex", r"(    static constexpr _Ty _(Infv|Nanv)\(\) noexcept \{)", r"""    static _Ty _\g<2>(_Ty) noexcept {
        return _\g<2>();
    }

\g<1>""", 6),
    ("inc/complex", r"(    constexpr complex\(const _Ty& _Realval = 0, const _Ty& _Imagval = 0\) noexcept // strengthened\n        : )(_Complex_base<[^>]*>)",
     r"""    complex(const _Fcomplex_value& _Right) noexcept : \g<2>(static_cast<_Ty>(_Right._Val[0]), static_cast<_Ty>(_Right._Val[1])) {}
    complex(const _Dcomplex_value& _Right) noexcept : \g<2>(static_cast<_Ty>(_Right._Val[0]), static_cast<_Ty>(_Right._Val[1])) {}
    complex(const _Lcomplex_value& _Right) noexcept : \g<2>(static_cast<_Ty>(_Right._Val[0]), static_cast<_Ty>(_Right._Val[1])) {}

\g<1>\g<2>""", 3),
    ("inc/complex", r"#if !_HAS_CXX20\n", "#if 1\n", 1),
    ("inc/complex", r"_CONSTEXPR20 void (real|imag)(\(const _Ty& _Right\) [^{]*\{\n[^\n]*\n        )(this->)", r"_CONSTEXPR20 _Ty \g<1>\g<2>return \g<3>", 2),
    # A program made objects without arguments through a function of their class, which the compiler makes for arguments that may be left out.
    ("inc/__msvc_filebuf.hpp", r"    basic_filebuf\(\) : _Mysb\(\) \{\n[^\n]*\n    \}\n\n    explicit basic_filebuf\(FILE\* const _File\)",
     "    explicit basic_filebuf(FILE* _File = nullptr)", 1),
    ("inc/sstream", r"    basic_stringbuf\(\) : [^\n]*\n\n(    explicit basic_stringbuf\(ios_base::openmode _Mode)\)", r"\g<1> = ios_base::in | ios_base::out)", 1),
    ("inc/sstream", r"    basic_istringstream\(\) : [^\n]*\n\n(    explicit basic_istringstream\(ios_base::openmode _Mode)\)", r"\g<1> = ios_base::in)", 1),
    ("inc/sstream", r"    basic_ostringstream\(\) : [^\n]*\n\n(    explicit basic_ostringstream\(ios_base::openmode _Mode)\)", r"\g<1> = ios_base::out)", 1),
    ("inc/sstream", r"    basic_stringstream\(\) : [^\n]*\n\n(    explicit basic_stringstream\(ios_base::openmode _Mode)\)", r"\g<1> = ios_base::in | ios_base::out)", 1),
    ("inc/strstream", r"    __CLR_OR_THIS_CALL strstreambuf\(\) \{[^\n]*\n[^\n]*\n    \}\n\n(    explicit __CLR_OR_THIS_CALL strstreambuf\(streamsize _Count)\)", r"\g<1> = 0)", 1),
    ("inc/xlocmes", r"    messages_base\(\) noexcept[^\n]*\n        : messages_base\(0\) \{\}\n(    explicit messages_base\(size_t _Refs)\)", r"\g<1> = 0)", 1),
    ("inc/sstream", r"_Mystr str\(\) const&", "_Mystr str() const", 4),
    ("inc/sstream", r"_Mystr str\(\) &&", "_Mystr _Take_str() &&", 4),
    ("inc/sstream", r"static int _Getstate\(", "int _Getstate(", 1),
    # The names of files were of either type for wide letters.
    *((name, rf"(?s)(    explicit {kind}\(\s*)const wchar_t(\* _Filename, ios_base::openmode _Mode = [^,]*,\s*int _Prot = ios_base::_Default_open_prot\)\n        : )",
       rf"\g<1>const unsigned short\g<2>{kind}(reinterpret_cast<const wchar_t*>(_Filename), _Mode, _Prot) {{}}\n\n\g<0>", 1)
      for name, kind in (("inc/fstream", "basic_ifstream"), ("inc/fstream", "basic_ofstream"), ("inc/fstream", "basic_fstream"))),
    ("inc/fstream", r"    void open\((\s*)const wchar_t(\* _Filename, ios_base::openmode _Mode = [^,]*,\s*int _Prot = ios_base::_Default_open_prot\) \{\n)",
     r"""    void open(\g<1>const unsigned short\g<2>        open(reinterpret_cast<const wchar_t*>(_Filename), _Mode, _Prot);
    }

\g<0>""", 3),
    ("inc/fstream", r"    void open\(const wchar_t\* _Filename, ios_base::open_mode _Mode\) \{\n",
     r"""    void open(const unsigned short* _Filename, ios_base::open_mode _Mode) {
        open(reinterpret_cast<const wchar_t*>(_Filename), static_cast<ios_base::openmode>(_Mode));
    }

\g<0>""", 3),
    ("inc/__msvc_filebuf.hpp", r"    basic_filebuf\* open\(const wchar_t(\* _Filename, ios_base::(?:openmode _Mode, int _Prot = ios_base::_Default_open_prot|open_mode _Mode)\) \{\n)",
     r"""    basic_filebuf* open(const unsigned short\g<1>        return open(reinterpret_cast<const wchar_t*>(_Filename), _Mode);
    }

\g<0>""", 2),
    # What throws the library's errors was no function of its own yet.
    *((name, r"\[\[noreturn\]\] _CRTIMP2_PURE (void __CLRCALL_PURE_OR_CDECL _X[a-z])", r"[[noreturn]] \g<1>", count) for name, count in
      (("inc/functional", 1), ("inc/regex", 1), ("inc/xutility", 6), ("src/locale0.cpp", 1), ("src/xthrow.cpp", 8))),
    ("inc/xlocnum", r"int __CLRCALL_OR_CDECL _Hexdig\(", "int __CLR_OR_THIS_CALL _Hexdig(", 1),
    ("inc/xiosbase", r"void __CLR_OR_THIS_CALL _Tidy\(\) noexcept", "void __cdecl _Tidy() noexcept", 1),
    # Facets made for a locale of a name, and what later versions pass along.
    ("inc/xlocale", r"    explicit __CLR_OR_THIS_CALL (codecvt|ctype)\(size_t _Refs = 0\) : (codecvt|ctype)_base\(_Refs\) \{\n", r"""protected:
    __CLR_OR_THIS_CALL \g<1>(const char* _Locname, size_t _Refs) : \g<2>_base(_Refs) {
        _Init(_Locinfo(_Locname));
    }

public:
\g<0>""", 6),
    ("inc/xlocnum", r"    // TRANSITION, ABI, unused now\n    int __CLRCALL_OR_CDECL _Getffld\(", r"""    int __CLRCALL_OR_CDECL _Getffld(char* _Ac, _InIt& _First, _InIt& _Last, const locale& _Loc) const {
        const auto _Parse_result = _Parse_fp_with_locale(_Ac, _MAX_SIG_DIG_V1, _First, _Last, _Loc);
        if (_Parse_result._Base == 0 || _Parse_result._Bad_grouping) {
            *_Ac = '\\0';
        }

        return 0;
    }

\g<0>""", 1),
    ("inc/xlocmon", r"    string _Getmfld\(_InIt& _First, _InIt& _Last, bool _Intl, ios_base& _Iosbase,\n", r"""    string_type _Getmfld(_InIt& _First, _InIt& _Last, bool _Intl, ios_base& _Iosbase) const {
        _Elem _Atoms[12];
        const string _Str = _Getmfld(_First, _Last, _Intl, _Iosbase, _Atoms);
        string_type _Val(_Str.size(), _Elem{});
        for (size_t _Idx = 0; _Idx < _Str.size(); ++_Idx) {
            _Val[_Idx] = _Atoms[_Str[_Idx] == '-' ? 10 : _Str[_Idx] - '0'];
        }

        return _Val;
    }

\g<0>""", 1),
    ("inc/xlocmon", r"    _OutIt _Putmfld\(\n", r"""    _OutIt _Putmfld(_OutIt _Dest, bool _Intl, ios_base& _Iosbase, _Elem _Fill, bool _Neg, string_type _Val) const {
        return _Putmfld(_Dest, _Intl, _Iosbase, _Fill, _Neg, _Val, _STD use_facet<ctype<_Elem>>(_Iosbase.getloc()).widen('0'));
    }

\g<0>""", 1),
    ("inc/xlocale", r"    const (locale& operator=\(const locale& _Right\) noexcept \{\n)", r"""private:
    explicit locale(_Locimp* _Made) noexcept : _Ptr(_Made) {}

public:
    locale& _Addfac(facet* _Facptr, size_t _Id, size_t _Catmask) {
        _Ptr->_Addfac(_Facptr, _Id);
        if (_Catmask != 0) {
            _Ptr->_Catmask = 0;
            _Ptr->_Name    = "*";
        }

        return *this;
    }

    \g<1>""", 1),
    ("inc/xlocale", r"#if !_HAS_CXX20\n(    _NODISCARD bool operator!=\(const locale& _Right\))", r"#if 1\n\g<1>", 1),
]

# What the library of 2005 had in another way than that of 2008.
CHANGES_2005 = [
    # A move that went well left the state alone.
    ("inc/istream", r"        if \(_State\) \{\n( *)    (_Myios::setstate\(_State\);)\n *\} else \{\n *_Myios::clear\(\);\n *\}", r"\g<1>\g<2>", 2),
    # Every iterator began with the container it belongs to, which those of streams don't have.
    ("inc/iterator", r"    (?=bool _Failed = false;|mutable streambuf_type\* _Strbuf;)", "    const void* _Container = nullptr;\n    ", 2),
    ("inc/xlocale", r"_Getcat\(&_Psave, &_Loc\)", "_Getcat(&_Psave)", 1),
    # Fixed and scientific together weren't hexadecimal yet but nothing at all.
    ("inc/xlocnum", r"(_Is_hex +)= _Float_flags == \(ios_base::fixed \| ios_base::scientific\)", r"\g<1>= false", 3),
    ("inc/xlocnum", r"\n            \} else if \(_Ffl == \(ios_base::scientific \| ios_base::fixed\)\) \{\n                _Ch = '[aA]';", "", 2),
    ("inc/xlocnum", r"\(_Iosbase\.flags\(\) & ios_base::floatfield\) != \(ios_base::scientific \| ios_base::fixed\)", "true", 1),
    # Categories were asked for without the locale a facet is made for, and punctuation without saying whether it is that of every locale.
    *((name, r"static size_t (?:__CLRCALL_OR_CDECL )?_Getcat\(const (locale::)?facet\*\* (_Ppf )?= nullptr, const locale\*( _Ploc)? = nullptr\) \{",
       r"""static size_t __cdecl _Getcat(const \g<1>facet** _Ppf = nullptr) {
        return _Getcat(_Ppf, &locale::classic());
    }

    static size_t __cdecl _Getcat(const \g<1>facet** \g<2>, const locale*\g<3>) {""", count) for name, count in
      (("inc/xlocale", 12), ("inc/xlocnum", 3), ("inc/xlocmon", 3), ("inc/xlocmes", 1), ("inc/xloctime", 4), ("inc/locale", 1))),
    ("inc/xlocnum", r"    (numpunct\(const _Locinfo& _Lobj, size_t _Refs) = 0, bool _Isdef = false\)", r"""    \g<1> = 0) : numpunct(_Lobj, _Refs, false) {}

    \g<1>, bool _Isdef)""", 1),
    ("inc/xlocnum", r"    (numpunct\(const char\* _Locname, size_t _Refs) = 0, bool _Isdef = false\)", r"""    \g<1> = 0) : numpunct(_Locname, _Refs, false) {}

    \g<1>, bool _Isdef)""", 1),
    ("inc/xlocmon", r"    (_Mpunct\(const (?:_Locinfo& |char\* ))(_\w+)(, size_t _Refs, bool _Intl), bool _Isdef = false\)\n",
     r"""    \g<1>\g<2>\g<3>) : _Mpunct(\g<2>, _Refs, _Intl, false) {}

    \g<1>\g<2>\g<3>, bool _Isdef)
""", 2),
    ("inc/xlocmon", r"    (moneypunct\(const _Locinfo& _Lobj, size_t _Refs) = 0, bool _Isdef = false\)", r"""    \g<1> = 0) : moneypunct(_Lobj, _Refs, false) {}

    \g<1>, bool _Isdef)""", 1),
    *((name, r"    void _Init\(const _Locinfo& _Lobj, bool _Isdef = false\) \{", """    void _Init(const _Locinfo& _Lobj) {
        _Init(_Lobj, false);
    }

    void _Init(const _Locinfo& _Lobj, bool _Isdef) {""", 1) for name in ("inc/xlocnum", "inc/xlocmon")),
    ("inc/__msvc_ostream.hpp", r"    __CLR_OR_THIS_CALL basic_ostream\(_Uninitialized, bool _Addit = true\) \{",
     r"""    __CLR_OR_THIS_CALL basic_ostream(_Uninitialized) {
        _Myios::_Addstd(this);
    }

    __CLR_OR_THIS_CALL basic_ostream(_Uninitialized, bool _Addit) {""", 1),
    # Each facet of a program was told to the library by its own function.
    ("inc/xlocale", r"(    public:\n)(        static size_t __cdecl _Getcat\(const facet\*\* _Ppf = nullptr\) \{)", r"""    private:
        static void __cdecl facet_Register(facet* _This);

\g<1>        void __CLR_OR_THIS_CALL _Register() {
            facet_Register(this);
        }

\g<2>""", 1),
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


def change_for_older(source, target, version):
    """Copies the library's headers and sources with the changes an older version needs."""
    shutil.rmtree(target, ignore_errors=True)
    for folder in ("inc", "src"):
        shutil.copytree(source / "stl" / folder, target / folder)
    for pattern, old, new, count in OLDER_CHANGES + (CHANGES_2012 if version <= 110 else []) + (CHANGES_2010 if version <= 100 else []) + (CHANGES_2008 if version <= 90 else []) \
            + (CHANGES_2005 if version <= 80 else []):
        made = 0
        for path in target.glob(pattern):
            if path.is_file():
                text, times = re.subn(old, lambda found: found.expand(new) if "\\g<" in new else new, path.read_text(encoding="utf-8"))
                if times:
                    path.write_text(text, encoding="utf-8")
                made += times
        if not made or (count is not None and made != count):
            raise SystemExit(f"{pattern}: {old!r} is there {made} times, not {count}")


def listed_sources(source, name):
    """The files a list of upstream's CMakeLists.txt names."""
    text = (source / "stl/CMakeLists.txt").read_text(encoding="utf-8")
    block = re.search(rf"^set\({name}\n(.*?)^\)", text, re.S | re.M).group(1)
    return [Path(line).stem for line in re.findall(r"src/(\w+\.cpp)", block)]


def tool_runner(env):
    """Runs a tool of the compiler, without its banner, in a folder."""
    def run(name, *arguments, folder):
        tool = shutil.which(name, path=env.get("PATH") or env.get("Path"))
        subprocess.run([tool, "/nologo", *map(str, arguments)], env=env, check=True, cwd=folder)

    return run


def build_concurrency(build, output, env, arch):
    """Builds concrt140.dll, whose import library stays in the build's folder."""
    run = tool_runner(env)
    shutil.rmtree(build, ignore_errors=True)
    build.mkdir(parents=True)
    run("cl", "/c", "/MP", "/O2", "/MD", "/EHsc", "/W3", "/std:c++17", "/D_CONCRTIMP=__declspec(dllexport)", "/D_CRTIMP2=", "/DNOMINMAX",
        *sorted(CONCURRENCY_PARTS.glob("*.cpp")), folder=build)
    run("link", "/dll", "/release", "/opt:ref,icf", f"/def:{CONCURRENCY_PARTS / f'older-{arch}.def'}",
        f"/out:{output / 'concrt140.dll'}", "/implib:concrt140.lib", *sorted(build.glob("*.obj")), folder=build)


def build_older(source, build, output, env, arch, version, concurrency, test):
    """Builds msvcp<version>.dll over the C runtime of the same version, whose import library is made from the names in its definition file."""
    run = tool_runner(env)
    tree = build / "tree"
    change_for_older(source, tree, version)
    left_out = OLDER_LEFT_OUT | (OLDEST_LEFT_OUT if version <= 90 else set())
    library = [name for name in listed_sources(source, "SOURCES") + ["instances"] if name not in left_out]
    extra = [name for name in listed_sources(source, "IMPLIB_SOURCES") + ["winapisupp"] if name not in left_out]
    tools = Path(env.get("VCToolsInstallDir") or env["VCTOOLSINSTALLDIR"])
    flags = ["/c", "/MP", "/O2", "/Gy", "/W3", "/Zp8", "/std:c++latest", "/permissive-", "/Zc:preprocessor", "/Zc:threadSafeInit-", "/Zc:sizedDealloc-",
             "/Zl", "/GS-", "/EHsc", "/d2FH4-", "/D_CRTBLD", "/D_VCRT_ALLOW_INTERNALS", "/D_HAS_OLD_IOSTREAMS_MEMBERS=1", "/DCRTDLL2", "/D_DLL",
             "/D_NO_CRT_STDIO_INLINE", "/D_USE_STD_VECTOR_ALGORITHMS=0", "/D_X86_" if arch == "x86" else "/D_AMD64_", f"/DRAVEN_CXX_VERSION={version}",
             f"/FI{OLDER_PARTS / 'older.h'}", f"/I{tree / 'inc'}", f"/I{tree / 'src'}", f"/I{tools / 'crt/src/vcruntime'}"]
    for folder, files in (("library", [tree / "src" / f"{name}.cpp" for name in library]), ("extra", [tree / "src" / f"{name}.cpp" for name in extra]),
                          ("own", [path for path in sorted(OLDER_PARTS.glob("*.cpp")) if path.stem not in left_out])):
        objects = build / folder
        objects.mkdir(parents=True, exist_ok=True)
        run("cl", *flags, *files, folder=objects)
    run("lib", "/out:extra.lib", *sorted((build / "extra").glob("*.obj")), folder=build)
    machine = {"x64": "X64", "x86": "X86"}[arch]
    name = f"msvcp{version}"
    # The library of 2013 has nearly all the names of those before it, which lists of their own complete. That of 2008 exports its classes whole.
    newest = OLDER_VERSIONS[0]
    lists = [OLDER_PARTS / f"msvcp{one}{suffix}.def" for one in OLDER_VERSIONS if one >= version and (one > 90) == (version > 90) for suffix in ("", f"-{arch}")]
    definition = build / f"{name}.def"
    definition.write_text("\n".join(path.read_text() for path in lists if path.exists()).replace(f"LIBRARY msvcp{newest if version > 90 else 90}.dll", f"LIBRARY {name}.dll"))
    # What the runtime of the version lacks is made in numbers.cpp.
    runtime = build / f"msvcr{version}.def"
    asked = (OLDER_PARTS / f"msvcr{newest}.def").read_text().replace(f"LIBRARY msvcr{newest}.dll", f"LIBRARY msvcr{version}.dll")
    missing = set().union(*(names for first, names in LATER_FUNCTIONS.items() if version <= first))
    runtime.write_text("".join(line for line in asked.splitlines(True) if line.strip() not in missing)
                       + "".join(f"\t{name}\n" for first, kinds in OLDEST_FUNCTIONS.items() if version <= first
                                 for kind, names in kinds.items() if kind in ("any", arch) for name in names))
    run("lib", f"/machine:{machine}", f"/def:{runtime}", f"/out:msvcr{version}.lib", folder=build)
    run("link", "/dll", "/nodefaultlib", "/release", "/opt:ref,icf", "/largeaddressaware", "/safeseh:no" if arch == "x86" else "/dynamicbase",
        "/entry:raven_library_entry", f"/machine:{machine}", f"/def:{definition}", f"/out:{output / name}.dll", f"/implib:{name}.lib",
        *sorted((build / "library").glob("*.obj")), *sorted((build / "own").glob("*.obj")), "extra.lib", concurrency, f"msvcr{version}.lib",
        "msvcrt.lib", "kernel32.lib", folder=build)
    # The program that tests it sees the library through the same headers.
    client = ROOT / "testdata/native_loader" / "cxx_2013_client.cpp"
    seen = [flag for flag in flags if flag not in ("/MP", "/D_CRTBLD", "/DCRTDLL2")]
    run("cl", *seen, client, f"/Fo{build / 'client.obj'}", folder=build)
    # What throws errors was the program's own before 2010.
    thrown = ["thrown.obj"] if version <= 90 else []
    if thrown:
        run("cl", *seen, tree / "src/xthrow.cpp", f"/Fo{build / 'thrown.obj'}", folder=build)
    run("link", "/nodefaultlib", "/release", "/entry:cxx_2013_entry", "/subsystem:console", f"/machine:{machine}",
        f"/out:{test / OLDER_CLIENTS[version]}.exe",
        "client.obj", *(build / "own" / f"{part}.obj" for part in ("runtime", "streams", "numbers")), *thrown, "extra.lib", f"{name}.lib", f"msvcr{version}.lib",
        "msvcrt.lib", "kernel32.lib", "user32.lib", folder=build)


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
    test = output / "test"
    test.mkdir()
    build_concurrency(source / "concurrency", output, env, args.arch)
    for version in OLDER_VERSIONS:
        build_older(source, source / f"older{version}", output, env, args.arch, version, source / "concurrency/concrt140.lib", test)
    for notice in ("LICENSE.txt", "NOTICE.txt"):
        shutil.copy2(source / notice, output / notice)
    compiler = shutil.which("cl", path=env.get("PATH") or env.get("Path"))
    for name, standard in CLIENTS.items():
        client = ROOT / "testdata/native_loader" / f"{name.replace('-', '_')}_client.cpp"
        subprocess.run([compiler, "/nologo", f"/std:{standard}", "/O2", "/MD", "/EHsc", "/W3", str(client), f"/Fe{test / name}.exe",
                        f"/Fo{build / 'client.obj'}", "/link", "/subsystem:console"], env=env, check=True)
    version = subprocess.run([compiler], env=env, capture_output=True, text=True, errors="replace").stderr.splitlines()[0]
    record = dict(repository=REPOSITORY, tag=TAG, commit=COMMIT, boost_math=math, architecture=args.arch, compiler=version,
                  files={path.relative_to(output).as_posix(): digest(path) for path in sorted(output.rglob("*")) if path.is_file()})
    (output / "provenance.json").write_text(json.dumps(record, indent=2) + "\n")
    print(output)


if __name__ == "__main__":
    main()
