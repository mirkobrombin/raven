/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The start of msvcirt.dll and the errors it knows. */
#include "streams.h"

extern "C" {
int _fltused = 0x9875;
extern void(__cdecl *raven_first_starter[])();
extern void(__cdecl *raven_last_starter[])();
/* The streams outlive every program; what they hold is written when the library goes. */
int __cdecl atexit(void(__cdecl *)()) { return 0; }
void __cdecl abort();
void __cdecl __std_terminate() { abort(); }
void raven_start_streams();
void raven_end_streams();
}
#pragma section(".CRT$XCA", read)
#pragma section(".CRT$XCZ", read)
__declspec(allocate(".CRT$XCA")) void(__cdecl *raven_first_starter[1])() = {};
__declspec(allocate(".CRT$XCZ")) void(__cdecl *raven_last_starter[1])() = {};

/* The description of every type starts with this table; the C library compares the names after it. */
extern "C" const void *const raven_type_table[1] __asm__("??_7type_info@@6B@") = { nullptr };
extern "C" EXPORT const char *__dummy_export;
const char *__dummy_export = nullptr;

extern "C" int __stdcall raven_main(void *, unsigned long reason, void *)
{
	enum { DETACH, ATTACH };
	if (reason == ATTACH) {
		raven_start_streams();
		for (void(__cdecl **starter)() = raven_first_starter + 1; starter < raven_last_starter; ++starter)
			if (*starter)
				(*starter)();
	} else if (reason == DETACH)
		raven_end_streams();
	return 1;
}

void *__cdecl operator new(size_t size) { return malloc(size ? size : 1); }
void *__cdecl operator new[](size_t size) { return operator new(size); }
void __cdecl operator delete(void *memory) { free(memory); }
void __cdecl operator delete(void *memory, size_t) { free(memory); }
/* Newer compilers have the destructor in every table of virtual functions free arrays too. */
void __cdecl operator delete[](void *memory) { free(memory); }
void __cdecl operator delete[](void *memory, size_t) { free(memory); }

extern "C" EXPORT void __cdecl _mtlock(_CRT_CRITICAL_SECTION *section) { EnterCriticalSection(section); }
extern "C" EXPORT void __cdecl _mtunlock(_CRT_CRITICAL_SECTION *section) { LeaveCriticalSection(section); }

exception::exception() : name_(nullptr), owned_(0) {}

exception::exception(const char *const &text) : name_(nullptr), owned_(1)
{
	if (!text)
		return;
	const size_t size = strlen(text) + 1;
	char *const copy = static_cast<char *>(malloc(size));
	if (copy)
		memcpy(copy, text, size);
	name_ = copy;
}

exception::exception(const exception &other) : name_(nullptr), owned_(0) { *this = other; }

exception &exception::operator=(const exception &other)
{
	if (this == &other)
		return *this;
	if (owned_)
		free(const_cast<char *>(name_));
	name_ = other.name_;
	owned_ = other.owned_;
	if (owned_ && name_) {
		const size_t size = strlen(name_) + 1;
		char *const copy = static_cast<char *>(malloc(size));
		if (copy)
			memcpy(copy, name_, size);
		name_ = copy;
	}
	return *this;
}

exception::~exception()
{
	if (owned_)
		free(const_cast<char *>(name_));
}

const char *exception::what() const { return name_ ? name_ : "Unknown exception"; }

logic_error::logic_error(const char *const &text) : exception(text) {}
logic_error::logic_error(const logic_error &other) : exception(other) {}
logic_error::logic_error(logic_error &&other) : exception(other) {}
logic_error &logic_error::operator=(const logic_error &other)
{
	exception::operator=(other);
	return *this;
}
logic_error &logic_error::operator=(logic_error &&other)
{
	exception::operator=(other);
	return *this;
}
logic_error::~logic_error() {}

#ifndef _WIN64
/* What a 32-bit program finds under the names of each class's own deletion, which the object's table knows best. */
void *__thiscall raven_delete_object(void ***object, unsigned int how) __asm__("_raven_delete_object");
void *__thiscall raven_delete_object(void ***object, unsigned int how)
{
	return reinterpret_cast<void *(__thiscall *)(void *, unsigned int)>(**object)(object, how);
}
#endif
