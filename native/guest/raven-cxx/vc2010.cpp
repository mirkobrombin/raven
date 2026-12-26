// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What msvcp100.dll has and msvcp110.dll does not: the lock of a stream buffer, the library's parts in the namespace std::tr1, the categories of
// errors, and locales told by the number of a language. scripts/provision-cxx.py changes the classes themselves.

#if RAVEN_CXX_VERSION <= 100

#include <Windows.h>
#include <istream>
#include <locale>
#include <new>
#include <stdlib.h>
#include <string.h>
#include <system_error>

// The other name a function is exported under. link.exe cuts such names in a list at their first @, so the lists hold the names alone.
#define ALSO_NAMED(name, function) __pragma(comment(linker, "/alternatename:" name "=" function))

namespace {

struct KnownLocale {
	KnownLocale *next;
	unsigned long locale;
	wchar_t name[LOCALE_NAME_MAX_LENGTH];
};

KnownLocale *volatile known_locales;

}

// The name of a language's locale, which lasts as long as the library; none for the C locale.
const wchar_t *__cdecl raven_locale_name(unsigned long locale)
{
	if (!locale)
		return nullptr;
	for (;;) {
		KnownLocale *const first = known_locales;
		for (const KnownLocale *one = first; one; one = one->next)
			if (one->locale == locale)
				return one->name;
		const auto made = static_cast<KnownLocale *>(calloc(1, sizeof(KnownLocale)));
		if (!made)
			return nullptr;
		made->next = first;
		made->locale = locale;
		LCIDToLocaleName(locale, made->name, LOCALE_NAME_MAX_LENGTH, 0);
		if (InterlockedCompareExchangePointer(reinterpret_cast<void *volatile *>(&known_locales), made, first) == first)
			return made->name;
		free(made);
	}
}

// The most bytes a character of a code page has.
int __cdecl raven_character_size(unsigned page)
{
	CPINFO information;
	return GetCPInfo(page, &information) ? static_cast<int>(information.MaxCharSize) : 1;
}

namespace std {

void __cdecl _Mutex::_Mutex_ctor(_Mutex *mutex)
{
	const auto section = new CRITICAL_SECTION;
	InitializeCriticalSection(section);
	mutex->_Mtx = section;
}

void __cdecl _Mutex::_Mutex_dtor(_Mutex *mutex)
{
	const auto section = static_cast<CRITICAL_SECTION *>(mutex->_Mtx);
	DeleteCriticalSection(section);
	delete section;
}

void __cdecl _Mutex::_Mutex_Lock(_Mutex *mutex)
{
	EnterCriticalSection(static_cast<CRITICAL_SECTION *>(mutex->_Mtx));
}

void __cdecl _Mutex::_Mutex_Unlock(_Mutex *mutex)
{
	LeaveCriticalSection(static_cast<CRITICAL_SECTION *>(mutex->_Mtx));
}

// The caller counts its reference itself.
_MRTIMP2_PURE locale::_Locimp *__CLRCALL_PURE_OR_CDECL locale::_Init()
{
	return _Init(false);
}

OLDER_EXPORT void __cdecl _Nomemory()
{
	throw bad_alloc();
}
