/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The C++ library of Visual C++ 6 through the names its programs import: texts, streams, numbers, files, locales, errors and complex
 * numbers, held against what Windows' own library answered. Built without optimization, so that every member is called in the library. */
#define EXPORT __declspec(dllimport)
#include "operators.h"
#include "errors.h"
#define IMPORTED
#define LETTER char
#include "instances.h"
#undef LETTER
#define WIDE
#define LETTER wchar_t
#include "instances.h"
#include "exception.cpp"

extern "C" {
int _fltused = 0x9875;
typedef char *va_list;
__declspec(dllimport) void *__stdcall GetStdHandle(unsigned int);
__declspec(dllimport) int __stdcall WriteFile(void *, const void *, unsigned int, unsigned int *, void *);
__declspec(dllimport) void __stdcall ExitProcess(unsigned int);
__declspec(dllimport) int __stdcall DeleteFileA(const char *);
int __cdecl _vsnprintf(char *, size_t, const char *, va_list);
}
extern "C" void __cdecl abort();
extern "C" void __cdecl __std_terminate() { abort(); }
extern "C" const void *const type_info_table[1] __asm__("??_7type_info@@6B@") = { nullptr };
void *__cdecl operator new(size_t size) { return malloc(size); }
void __cdecl operator delete(void *memory) { free(memory); }
void __cdecl operator delete(void *memory, size_t) { free(memory); }

#ifndef SHOW_LINES
#include "cxx6_library_answers.inc"
#endif
static unsigned int line_number, good, bad;

static void write(const char *text, int length)
{
	unsigned int done;
	WriteFile(GetStdHandle(-11), text, length, &done, nullptr);
}

/* One line, by its sum; zero stands for one that nobody expects to be the same. */
static void note(const char *format, ...)
{
	char text[2048], where[64];
	va_list values;
	__builtin_va_start(values, format);
	int length = _vsnprintf(text, sizeof text - 2, format, values);
	__builtin_va_end(values);
	if (length < 0)
		length = sizeof text - 2;
	text[length++] = '\n';
#ifdef SHOW_LINES
	write(text, length);
	(void)where;
#else
	unsigned int sum = 2166136261u;
	for (int at = 0; at < length; ++at)
		sum = (sum ^ static_cast<unsigned char>(text[at])) * 16777619u;
	const unsigned int expected = line_number < sizeof answers / sizeof *answers ? answers[line_number] : 1;
	if (expected && expected != sum) {
		++bad;
		write(where, _snprintf(where, sizeof where, "FAIL line %u: ", line_number + 1));
		write(text, length);
	} else
		++good;
#endif
	++line_number;
}

using namespace std;
