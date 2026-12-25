/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The streams from before the C++ standard library through the names programs import from msvcirt.dll: numbers and texts written and read,
 * buffers over memory, files and the C library's files, held against what Windows' own library answered. */
#define EXPORT __declspec(dllimport)
#include "streams.h"

extern "C" {
int _fltused = 0x9875;
typedef char *va_list;
__declspec(dllimport) void *__stdcall GetStdHandle(unsigned int);
__declspec(dllimport) int __stdcall WriteFile(void *, const void *, unsigned int, unsigned int *, void *);
__declspec(dllimport) void __stdcall ExitProcess(unsigned int);
__declspec(dllimport) int __stdcall DeleteFileA(const char *);
int __cdecl _vsnprintf(char *, size_t, const char *, va_list);
FILE *__cdecl fopen(const char *, const char *);
int __cdecl fclose(FILE *);
size_t __cdecl fread(void *, size_t, size_t, FILE *);
size_t __cdecl fwrite(const void *, size_t, size_t, FILE *);
void __cdecl abort();
void __cdecl __std_terminate() { abort(); }
}
extern "C" const void *const type_info_table[1] __asm__("??_7type_info@@6B@") = { nullptr };
void *__cdecl operator new(size_t size) { return malloc(size); }
void __cdecl operator delete(void *memory) { free(memory); }
void __cdecl operator delete(void *memory, size_t) { free(memory); }

#ifndef SHOW_LINES
#include "old_streams_answers.inc"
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

/* What a stream over memory wrote, its state and its width afterwards. */
static void wrote(const char *what, ostrstream &stream)
{
	const int count = stream.pcount();
	char text[600];
	int at = 0;
	const char *const from = stream.str();
	for (int index = 0; index < count && at < 590; ++index)
		at += from[index] ? (text[at] = from[index], 1) : (text[at] = '\\', text[at + 1] = '0', 2);
	text[at] = '\0';
	stream.rdbuf()->freeze(0);
	note("%s: %d [%s] state %d width %d", what, count, text, stream.rdstate(), stream.width());
}

static const long flag_sets[] = { 0, ios::dec, ios::hex, ios::oct, ios::hex | ios::showbase, ios::hex | ios::showbase | ios::uppercase, ios::oct | ios::showbase,
	ios::showpos, ios::showpos | ios::left, ios::showpos | ios::internal, ios::hex | ios::showbase | ios::internal, ios::hex | ios::oct | ios::showbase,
	ios::hex | ios::showpos, ios::right, ios::left | ios::right, ios::dec | ios::showbase };
