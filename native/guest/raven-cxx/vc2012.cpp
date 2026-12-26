// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What msvcp110.dll and msvcp100.dll have and msvcp120.dll does not: the manipulators of each kind of stream, directories listed into plain pointers, the test of
// a stream as a pointer, the kinds of wide characters, and what tasks asked of the library.

#if RAVEN_CXX_VERSION <= 110

#include <Windows.h>
#include <ctype.h>
#include <ostream>
#include <string.h>
#include <wctype.h>

// The other name a function is exported under.
#define ALSO_NAMED(name, function) __pragma(comment(linker, "/alternatename:" name "=" function))

namespace std {

#define MANIPULATORS(type) \
	OLDER_EXPORT basic_ostream<type> &__cdecl endl(basic_ostream<type> &stream) { return endl<type, char_traits<type>>(stream); } \
	OLDER_EXPORT basic_ostream<type> &__cdecl ends(basic_ostream<type> &stream) { return ends<type, char_traits<type>>(stream); } \
	OLDER_EXPORT basic_ostream<type> &__cdecl flush(basic_ostream<type> &stream) { return flush<type, char_traits<type>>(stream); }

MANIPULATORS(char)
MANIPULATORS(wchar_t)
MANIPULATORS(unsigned short)

// Folders, futures and tasks came with Visual C++ 2010 and later.
#if RAVEN_CXX_VERSION > 90
OLDER_EXPORT const char *__cdecl _Future_error_map(int error);

OLDER_EXPORT const char *__cdecl _Get_future_error_what(int error)
{
	return _Future_error_map(error);
}

namespace tr2 { namespace sys {

enum file_type : int;

// Each room of a path holds as many characters as the library's own functions say.
template <class Letter>
struct Listing {
	using Room = Letter[MAX_PATH];
	using Open = void *(__cdecl *)(Room &, const Letter *, int &, file_type &);
	using Read = Letter *(__cdecl *)(Room &, void *, file_type &);
	using Current = Letter *(__cdecl *)(Room &);
};

#define DIRECTORY_CALLS(type) \
	OLDER_EXPORT void *__cdecl _Open_dir(type (&target)[MAX_PATH], const type *path, int &error, file_type &kind); \
	OLDER_EXPORT type *__cdecl _Read_dir(type (&target)[MAX_PATH], void *listing, file_type &kind); \
	OLDER_EXPORT type *__cdecl _Current_get(type (&target)[MAX_PATH]); \
	OLDER_EXPORT void *__cdecl _Open_dir(type *target, const type *path, int &error, file_type &kind) \
	{ \
		return static_cast<Listing<type>::Open>(&_Open_dir)(reinterpret_cast<Listing<type>::Room &>(*target), path, error, kind); \
	} \
	OLDER_EXPORT type *__cdecl _Read_dir(type *target, void *listing, file_type &kind) \
	{ \
		return static_cast<Listing<type>::Read>(&_Read_dir)(reinterpret_cast<Listing<type>::Room &>(*target), listing, kind); \
	} \
	OLDER_EXPORT type *__cdecl _Current_get(type *target) \
	{ \
		return static_cast<Listing<type>::Current>(&_Current_get)(reinterpret_cast<Listing<type>::Room &>(*target)); \
	}

DIRECTORY_CALLS(char)
DIRECTORY_CALLS(wchar_t)

} }
#endif

}

#if RAVEN_CXX_VERSION > 90
namespace Concurrency {

class task_canceled : public std::exception {};

__declspec(dllimport) bool __cdecl is_current_task_group_canceling();

OLDER_EXPORT void __cdecl cancel_current_task()
{
	throw task_canceled();
}

OLDER_EXPORT bool __cdecl is_task_cancellation_requested()
{
	return is_current_task_group_canceling();
}

namespace details {

namespace platform {

OLDER_EXPORT unsigned int __cdecl GetNextAsyncId();

}

OLDER_EXPORT unsigned long __cdecl _GetCurrentThreadId()
{
	return GetCurrentThreadId();
}

OLDER_EXPORT unsigned int __cdecl _GetNextAsyncId()
{
	return platform::GetNextAsyncId();
}

}

}
#endif

extern "C" {

// The kinds of characters, by the bits iswctype tests, and the two ways to change a letter.
unsigned short __cdecl raven_wctype(const char *name)
{
	static const struct {
		const char *name;
		unsigned short kind;
	} kinds[] = {{"alnum", _ALPHA | _DIGIT}, {"alpha", _ALPHA}, {"cntrl", _CONTROL}, {"digit", _DIGIT}, {"graph", _PUNCT | _ALPHA | _DIGIT},
		{"lower", _LOWER}, {"print", _BLANK | _PUNCT | _ALPHA | _DIGIT}, {"punct", _PUNCT}, {"space", _SPACE}, {"upper", _UPPER}, {"xdigit", _HEX},
		{"blank", 0}};
	for (const auto &one : kinds)
		if (!strcmp(one.name, name))
			return one.kind;
	return 0;
}

constexpr unsigned short to_upper = 1, to_lower = 2;

unsigned short __cdecl raven_wctrans(const char *name)
{
	return !strcmp(name, "tolower") ? to_lower : !strcmp(name, "toupper") ? to_upper : 0;
}

wint_t __cdecl raven_towctrans(wint_t letter, unsigned short way)
{
	return way == to_upper ? towupper(letter) : towlower(letter);
}

// These only made the compiler lay the classes out as it should, and nobody calls them. A member function without arguments takes its
// object where a __fastcall one takes the first of its own.
void __fastcall raven_layout_mark(void *) {}

}

#ifdef _WIN64
#define LAYOUT_MARK(number, stream, letter) \
	ALSO_NAMED("?_Add_vtordisp" number "@?$basic_" stream "@" letter "U?$char_traits@" letter "@std@@@std@@UEAAXXZ", "raven_layout_mark")
#else
#define LAYOUT_MARK(number, stream, letter) \
	ALSO_NAMED("?_Add_vtordisp" number "@?$basic_" stream "@" letter "U?$char_traits@" letter "@std@@@std@@UAEXXZ", "@raven_layout_mark@4")
#endif
#define LAYOUT_MARKS(letter) \
	LAYOUT_MARK("1", "ios", letter) LAYOUT_MARK("2", "ios", letter) LAYOUT_MARK("1", "istream", letter) LAYOUT_MARK("2", "ostream", letter)
LAYOUT_MARKS("D")
LAYOUT_MARKS("G")
LAYOUT_MARKS("_W")

#endif
