/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The start of msvcp60.dll, its lock, and the errors it throws. */
#include "ios.h"
#include "errors.h"

extern "C" {
int _fltused = 0x9875;
bool __cdecl __uncaught_exception();
void __cdecl abort();
extern void(__cdecl *raven_first_starter[])();
extern void(__cdecl *raven_last_starter[])();
/* The streams outlive every program: what they hold is written when the C library closes its files. */
int __cdecl atexit(void(__cdecl *)()) { return 0; }
void __cdecl __std_terminate() { abort(); }
}
#pragma section(".CRT$XCA", read)
#pragma section(".CRT$XCZ", read)
__declspec(allocate(".CRT$XCA")) void(__cdecl *raven_first_starter[1])() = {};
__declspec(allocate(".CRT$XCZ")) void(__cdecl *raven_last_starter[1])() = {};

/* The description of every type starts with this table; the C library compares the names after it. */
extern "C" const void *const raven_type_table[1] __asm__("??_7type_info@@6B@") = { nullptr };

static raven_section section;

extern "C" int __stdcall raven_main(void *, unsigned long reason, void *)
{
	enum { DETACH, ATTACH };
	if (reason == ATTACH) {
		InitializeCriticalSection(&section);
		for (void(__cdecl **starter)() = raven_first_starter + 1; starter < raven_last_starter; ++starter)
			if (*starter)
				(*starter)();
	} else if (reason == DETACH)
		DeleteCriticalSection(&section);
	return 1;
}

void *__cdecl operator new(size_t size)
{
	void *const memory = malloc(size ? size : 1);
	if (!memory)
		std::_Nomemory();
	return memory;
}

void __cdecl operator delete(void *memory) { free(memory); }
void __cdecl operator delete(void *memory, size_t) { free(memory); }
/* Newer compilers have the destructor in every table of virtual functions free arrays too. */
void __cdecl operator delete[](void *memory) { free(memory); }
void __cdecl operator delete[](void *memory, size_t) { free(memory); }

namespace std {

const nothrow_t nothrow = {};
const fpos_t _Fpz = 0;

_Lockit::_Lockit() { EnterCriticalSection(&section); }
_Lockit::~_Lockit() { LeaveCriticalSection(&section); }

bool __cdecl uncaught_exception() { return __uncaught_exception(); }

void __cdecl _Nomemory()
{
	static const bad_alloc none;
	throw none;
}

void __cdecl _Xlen() { throw length_error(string("string too long")); }
void __cdecl _Xran() { throw out_of_range(string("invalid string position")); }

void logic_error::_Doraise() const { throw *this; }
void runtime_error::_Doraise() const { throw *this; }
void domain_error::_Doraise() const { throw *this; }
void length_error::_Doraise() const { throw *this; }
void out_of_range::_Doraise() const { throw *this; }
void range_error::_Doraise() const { throw *this; }
void overflow_error::_Doraise() const { throw *this; }
void underflow_error::_Doraise() const { throw *this; }
void ios_base::failure::_Doraise() const { throw *this; }
void bad_alloc::_Doraise() const { throw *this; }
void bad_cast::_Doraise() const { throw *this; }
void bad_typeid::_Doraise() const { throw *this; }
void bad_exception::_Doraise() const { throw *this; }

}
