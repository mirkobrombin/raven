// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What the C++ library asks of the C runtime and the runtime of an older Visual C++ does not have, made from what it does have.

#include <Windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "older_file.h"

extern "C" {

typedef void(__cdecl *Action)(void);
typedef struct {
	const char *what;
	bool owned;
} WhatText;

__declspec(dllimport) OlderFile *__cdecl __iob_func(void);
__declspec(dllimport) void __cdecl _initterm(Action *first, Action *last);
__declspec(dllimport) void __cdecl _lock(int number);
__declspec(dllimport) void __cdecl _unlock(int number);
void raven_threads_detached(void);

__declspec(dllimport) bool __cdecl __uncaught_exception(void);

// The C++ name of a function of the runtime that newer code calls by a C name.
#ifdef _WIN64
#pragma comment(linker, "/alternatename:terminate=?terminate@@YAXXZ")
#pragma comment(linker, "/alternatename:__std_terminate=?terminate@@YAXXZ")
#pragma comment(linker, "/alternatename:_set_new_handler=?_set_new_handler@@YAP6AH_K@ZP6AH0@Z@Z")
#else
#pragma comment(linker, "/alternatename:_terminate=?terminate@@YAXXZ")
#pragma comment(linker, "/alternatename:___std_terminate=?terminate@@YAXXZ")
#pragma comment(linker, "/alternatename:__set_new_handler=?_set_new_handler@@YAP6AHI@ZP6AHI@Z@Z")
#pragma comment(linker, "/alternatename:__CxxThrowException@8=_raven_throw@8")

// The runtime exports it without the size of its arguments, which an import library cannot say.
__declspec(noreturn) void __stdcall raven_throw(void *object, const void *type)
{
	const ULONG_PTR arguments[] = {0x19930520, reinterpret_cast<ULONG_PTR>(object), reinterpret_cast<ULONG_PTR>(type)};
	RaiseException(0xe06d7363, EXCEPTION_NONCONTINUABLE, 3, arguments);
	__assume(0);
}
#endif

// Only the code that ends the program over an exception in the destructor of an array's element writes here.
void **__cdecl __current_exception(void)
{
	static void *record;
	return &record;
}

void **__cdecl __current_exception_context(void)
{
	static void *context;
	return &context;
}

FILE *__cdecl __acrt_iob_func(unsigned index)
{
	return reinterpret_cast<FILE *>(__iob_func() + index);
}

// The runtime guards the change of the program's locale with its lock number twelve.
void __cdecl _lock_locales(void)
{
	_lock(12);
}

void __cdecl _unlock_locales(void)
{
	_unlock(12);
}

void __cdecl __std_exception_copy(const WhatText *from, WhatText *to)
{
	to->what = from->what;
	to->owned = false;
	if (!from->owned || !from->what)
		return;
	const size_t size = strlen(from->what) + 1;
	const auto text = static_cast<char *>(malloc(size));
	if (text)
		memcpy(text, from->what, size);
	to->what = text;
	to->owned = text != nullptr;
}
