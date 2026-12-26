// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What msvcp90.dll and msvcp80.dll have and msvcp100.dll does not: the classes of files, texts, money and messages, which programs of that time
// imported whole, and the functions that hand out the library's variables. strings2008.cpp has the strings themselves.

#if RAVEN_CXX_VERSION <= 90

#include <complex>
#include <fstream>
#include <iostream>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <strstream>
#include <Windows.h>

// The runtime of the time went on after telling the program of an argument that cannot be, which the library's own checks never do.
extern "C" {

__declspec(dllimport) void __cdecl _invalid_parameter_noinfo(void);

__declspec(noreturn) void __cdecl raven_stopped_argument(void)
{
	_invalid_parameter_noinfo();
	abort();
}

#ifdef _WIN64
#pragma comment(linker, "/alternatename:_invalid_parameter_noinfo_noreturn=raven_stopped_argument")
extern const void *const __imp__invalid_parameter_noinfo_noreturn = reinterpret_cast<const void *>(raven_stopped_argument);
#else
#pragma comment(linker, "/alternatename:__invalid_parameter_noinfo_noreturn=_raven_stopped_argument")
extern const void *const _imp___invalid_parameter_noinfo_noreturn = reinterpret_cast<const void *>(raven_stopped_argument);
#endif
}

__declspec(noreturn) void __cdecl raven_string_too_long()
{
	throw std::length_error("string too long");
}

__declspec(noreturn) void __cdecl raven_string_place()
{
	throw std::out_of_range("invalid string position");
}

__declspec(noreturn) void __cdecl raven_string_argument()
{
	throw std::invalid_argument("invalid string argument");
}

// The numbers the functions on complex numbers kept, which programs that had those functions in line read from the library.
#define ALSO_NAMED(name, function) __pragma(comment(linker, "/alternatename:" name "=" function))
extern "C" {

extern const float raven_log_low_f = 1.42860677e-06F;
extern const double raven_log_low = 1.4286068203094173e-06;
extern const float raven_log_high_f = 0.693145752F;
extern const double raven_log_high = 0.693145751953125;
extern const float raven_silver_high_f = 2.41421342F;
extern const double raven_silver_high = 2.4142134189605713;
extern const float raven_silver_low_f = 1.43412521e-07F;
extern const double raven_silver_low = 1.434125237597392e-07;
extern const float raven_root_f = 1.41421354F;
extern const double raven_root = 1.4142135623730951;

__declspec(noreturn) void __cdecl raven_letter_place()
{
	throw std::out_of_range("out of range in ctype<T>");
}

}

#ifdef _WIN64
ALSO_NAMED("?_Cl@?5???$log@M@std@@YA?AV?$complex@M@1@AEBV21@@Z@4MB", "raven_log_low_f")
ALSO_NAMED("?_Cl@?5???$log@N@std@@YA?AV?$complex@N@1@AEBV21@@Z@4NB", "raven_log_low")
ALSO_NAMED("?_Cm@?5???$log@M@std@@YA?AV?$complex@M@1@AEBV21@@Z@4MB", "raven_log_high_f")
ALSO_NAMED("?_Cm@?5???$log@N@std@@YA?AV?$complex@N@1@AEBV21@@Z@4NB", "raven_log_high")
ALSO_NAMED("?_Oneplusroot2high@?CA@???$_Fabs@M@std@@YAMAEBV?$complex@M@1@PEAH@Z@4MB", "raven_silver_high_f")
ALSO_NAMED("?_Oneplusroot2high@?CA@???$_Fabs@N@std@@YANAEBV?$complex@N@1@PEAH@Z@4NB", "raven_silver_high")
ALSO_NAMED("?_Oneplusroot2low@?CA@???$_Fabs@M@std@@YAMAEBV?$complex@M@1@PEAH@Z@4MB", "raven_silver_low_f")
ALSO_NAMED("?_Oneplusroot2low@?CA@???$_Fabs@N@std@@YANAEBV?$complex@N@1@PEAH@Z@4NB", "raven_silver_low")
ALSO_NAMED("?_Root2@?CA@???$_Fabs@M@std@@YAMAEBV?$complex@M@1@PEAH@Z@4MB", "raven_root_f")
ALSO_NAMED("?_Root2@?CA@???$_Fabs@N@std@@YANAEBV?$complex@N@1@PEAH@Z@4NB", "raven_root")
ALSO_NAMED("?_Xran@ctype_base@std@@KAXXZ", "raven_letter_place")
ALSO_NAMED("?table@?$ctype@D@std@@IEBAPEBFXZ", "?table@?$ctype@D@std@@QEBAPEBFXZ")
ALSO_NAMED("?classic_table@?$ctype@D@std@@KAPEBFXZ", "?classic_table@?$ctype@D@std@@SAPEBFXZ")
#else
ALSO_NAMED("?_Cl@?5???$log@N@std@@YA?AV?$complex@N@1@ABV21@@Z@4NB", "_raven_log_low")
ALSO_NAMED("?_Oneplusroot2low@?CA@???$_Fabs@N@std@@YANABV?$complex@N@1@PAH@Z@4NB", "_raven_silver_low")
ALSO_NAMED("?_Root2@?CA@???$_Fabs@N@std@@YANABV?$complex@N@1@PAH@Z@4NB", "_raven_root")
ALSO_NAMED("?_Xran@ctype_base@std@@KAXXZ", "_raven_letter_place")
ALSO_NAMED("?table@?$ctype@D@std@@IBEPBFXZ", "?table@?$ctype@D@std@@QBEPBFXZ")
ALSO_NAMED("?classic_table@?$ctype@D@std@@KAPBFXZ", "?classic_table@?$ctype@D@std@@SAPBFXZ")
#endif
