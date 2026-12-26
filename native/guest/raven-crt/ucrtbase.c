/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven C runtime component: the Universal CRT entry points that Windows programs import from ucrtbase.dll.
 *
 * This is Raven code on the public Windows headers. It covers program startup, memory, strings, formatted output and the
 * standard streams; it grows with the programs that need it. */
#define WIN32_LEAN_AND_MEAN
#define _UCRT 1
#define _CTYPE_DISABLE_MACROS
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>

#define CRT __declspec(dllexport)

/* The classification names are macros in the public headers; this file defines the functions behind them. */
#undef isdigit
#undef isalpha
#undef isalnum
#undef isspace
#undef isupper
#undef islower
#undef isxdigit
#undef iswspace
#undef iswdigit
#undef iswalpha
#undef iswalnum
#undef iswcntrl
#undef iswupper
#undef iswlower
#undef iswxdigit
#undef iswpunct
#undef tolower
#undef toupper
#undef towlower
#undef towupper

#include "ucrtbase_locale.h"
CRT int *_errno(void);
CRT void _invalid_parameter_noinfo(void);

/* A function called with what it cannot take: errno says so, and the program's handler of invalid parameters hears of it. */
static int refuse(int error)
{
	*_errno() = error;
	_invalid_parameter_noinfo();
	return error;
}

/* Leaves the function with an answer unless a condition holds that its caller answers for. */
#define EXPECT(condition, answer) \
	do { \
		if (!(condition)) { \
			refuse(22); \
			return answer; \
		} \
	} while (0)
/* What a comparison answers when it is not made. */
#define NOT_COMPARED 0x7fffffff

#define FLOAT_POINT decimal_point()
#include "ucrtbase_float.c"

/* ---- memory and strings: string instructions for the block moves, plain loops elsewhere, no compiler idiom recognition, so they cannot call themselves ---- */
#define PLAIN __attribute__((optimize("no-tree-loop-distribute-patterns")))

CRT PLAIN void *memcpy(void *to, const void *from, size_t count)
{
	void *start = to;
	__asm__ volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(count) : : "memory");
	return start;
}

CRT PLAIN void *memmove(void *to, const void *from, size_t count)
{
	void *start = to;
	if ((const unsigned char *)to <= (const unsigned char *)from || (const unsigned char *)to >= (const unsigned char *)from + count) {
		__asm__ volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(count) : : "memory");
	} else if (count) {
		to = (unsigned char *)to + count - 1;
		from = (const unsigned char *)from + count - 1;
		__asm__ volatile("std\n\trep movsb\n\tcld" : "+D"(to), "+S"(from), "+c"(count) : : "memory");
	}
	return start;
}

CRT PLAIN void *memset(void *to, int value, size_t count)
{
	void *start = to;
	__asm__ volatile("rep stosb" : "+D"(to), "+c"(count) : "a"(value) : "memory");
	return start;
}

CRT PLAIN int memcmp(const void *left, const void *right, size_t count)
{
	const unsigned char *a = left, *b = right;
	for (; count; --count, ++a, ++b)
		if (*a != *b)
			return *a < *b ? -1 : 1;
	return 0;
}

CRT void *memchr(const void *block, int value, size_t count)
{
	const unsigned char *a = block;
	for (; count; --count, ++a)
		if (*a == (unsigned char)value)
			return (void *)a;
	return NULL;
}

CRT size_t strlen(const char *text)
{
	const char *at = text;
	while (*at)
		++at;
	return (size_t)(at - text);
}

CRT size_t wcslen(const wchar_t *text)
{
	const wchar_t *at = text;
	while (*at)
		++at;
	return (size_t)(at - text);
}

CRT int strcmp(const char *a, const char *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return (unsigned char)*a - (unsigned char)*b;
}

CRT int strncmp(const char *a, const char *b, size_t count)
{
	while (count && *a && *a == *b)
		++a, ++b, --count;
	return count ? (unsigned char)*a - (unsigned char)*b : 0;
}

CRT int wcscmp(const wchar_t *a, const wchar_t *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return (int)*a - (int)*b;
}

CRT int wcsncmp(const wchar_t *a, const wchar_t *b, size_t count)
{
	while (count && *a && *a == *b)
		++a, ++b, --count;
	return count ? (int)*a - (int)*b : 0;
}

CRT char *strcpy(char *to, const char *from)
{
	char *start = to;
	while ((*to++ = *from++))
		;
	return start;
}

CRT char *strncpy(char *to, const char *from, size_t count)
{
	size_t index = 0;
	for (; index < count && from[index]; ++index)
		to[index] = from[index];
	for (; index < count; ++index)
		to[index] = 0;
	return to;
}

CRT wchar_t *wcscpy(wchar_t *to, const wchar_t *from)
{
	wchar_t *start = to;
	while ((*to++ = *from++))
		;
	return start;
}

CRT wchar_t *wcsncpy(wchar_t *to, const wchar_t *from, size_t count)
{
	size_t index = 0;
	for (; index < count && from[index]; ++index)
		to[index] = from[index];
	for (; index < count; ++index)
		to[index] = 0;
	return to;
}

CRT char *strcat(char *to, const char *from)
{
	strcpy(to + strlen(to), from);
	return to;
}

CRT wchar_t *wcscat(wchar_t *to, const wchar_t *from)
{
	wcscpy(to + wcslen(to), from);
	return to;
}

CRT char *strchr(const char *text, int value)
{
	for (;; ++text) {
		if (*text == (char)value)
			return (char *)text;
		if (!*text)
			return NULL;
	}
}

CRT char *strrchr(const char *text, int value)
{
	const char *found = NULL;
	for (;; ++text) {
		if (*text == (char)value)
			found = text;
		if (!*text)
			return (char *)found;
	}
}

CRT wchar_t *wcschr(const wchar_t *text, wchar_t value)
{
	for (;; ++text) {
		if (*text == value)
			return (wchar_t *)text;
		if (!*text)
			return NULL;
	}
}

CRT wchar_t *wcsrchr(const wchar_t *text, wchar_t value)
{
	const wchar_t *found = NULL;
	for (;; ++text) {
		if (*text == value)
			found = text;
		if (!*text)
			return (wchar_t *)found;
	}
}

CRT char *strstr(const char *text, const char *pattern)
{
	size_t length = strlen(pattern);
	if (!length)
		return (char *)text;
	for (; *text; ++text)
		if (!strncmp(text, pattern, length))
			return (char *)text;
	return NULL;
}

CRT wchar_t *wcsstr(const wchar_t *text, const wchar_t *pattern)
{
	size_t length = wcslen(pattern);
	if (!length)
		return (wchar_t *)text;
	for (; *text; ++text)
		if (!wcsncmp(text, pattern, length))
			return (wchar_t *)text;
	return NULL;
}

CRT int _stricmp(const char *a, const char *b)
{
	EXPECT(a && b, NOT_COMPARED);
	while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b))
		++a, ++b;
	return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

CRT int _strnicmp(const char *a, const char *b, size_t count)
{
	if (!count)
		return 0;
	EXPECT(a && b && count <= 0x7fffffff, NOT_COMPARED);
	while (count && *a && tolower((unsigned char)*a) == tolower((unsigned char)*b))
		++a, ++b, --count;
	return count ? tolower((unsigned char)*a) - tolower((unsigned char)*b) : 0;
}

/* A whole number at the start of a text: blanks, a sign, the 0x of base 16 when a digit follows it, and the digits. `most` is the largest value
 * and, with `whole_sign`, one more below zero; past it errno is ERANGE and the value that end of the range. A text without a number reads
 * nothing. */
#define WHOLE_READER(name, character) \
	static unsigned long long name(const character *text, character **end, int base, unsigned long long most, int whole_sign) \
	{ \
		const character *at = text, *read = text; \
		unsigned long long value = 0; \
		int over = 0; \
		if (end) \
			*end = (character *)text; \
		EXPECT(text && base >= 0 && base != 1 && base <= 36, 0); \
		while (*at == ' ' || (*at >= 9 && *at <= 13)) \
			++at; \
		const int negative = *at == '-'; \
		if (*at == '-' || *at == '+') \
			++at; \
		if ((base == 0 || base == 16) && at[0] == '0' && (at[1] == 'x' || at[1] == 'X') && whole_digit(at[2]) < 16) { \
			at += 2; \
			base = 16; \
		} else if ((base == 0 || base == 16) && at[0] == '0' && (at[1] == 'x' || at[1] == 'X')) \
			return 0; \
		else if (base == 0) \
			base = at[0] == '0' ? 8 : 10; \
		for (int digit; (digit = whole_digit(*at)) < base; read = ++at) { \
			over |= value > (~0ULL - (unsigned)digit) / (unsigned)base; \
			value = value * (unsigned)base + (unsigned)digit; \
		} \
		if (end) \
			*end = (character *)read; \
		const unsigned long long limit = whole_sign && negative ? most + 1 : most; \
		if (over || value > limit) { \
			*_errno() = 34; \
			return whole_sign && negative ? 0 - limit : limit; \
		} \
		return negative ? 0 - value : value; \
	}

static int whole_digit(wchar_t letter)
{
	if (letter >= '0' && letter <= '9')
		return letter - '0';
	letter |= 32;
	return letter >= 'a' && letter <= 'z' ? letter - 'a' + 10 : 99;
}

WHOLE_READER(whole_number, char)
WHOLE_READER(whole_wide_number, wchar_t)
#define MOST_LONG 0x7fffffffULL
#define MOST_LONG_LONG 0x7fffffffffffffffULL

CRT long strtol(const char *text, char **end, int base) { return (long)whole_number(text, end, base, MOST_LONG, 1); }
CRT unsigned long strtoul(const char *text, char **end, int base) { return (unsigned long)whole_number(text, end, base, 0xffffffff, 0); }
CRT long long _strtoi64(const char *text, char **end, int base) { return (long long)whole_number(text, end, base, MOST_LONG_LONG, 1); }
CRT long wcstol(const wchar_t *text, wchar_t **end, int base) { return (long)whole_wide_number(text, end, base, MOST_LONG, 1); }
CRT unsigned long wcstoul(const wchar_t *text, wchar_t **end, int base) { return (unsigned long)whole_wide_number(text, end, base, 0xffffffff, 0); }
CRT long long _wcstoi64(const wchar_t *text, wchar_t **end, int base) { return (long long)whole_wide_number(text, end, base, MOST_LONG_LONG, 1); }

CRT int atoi(const char *text) { return (int)strtol(text, NULL, 10); }
CRT long atol(const char *text) { return strtol(text, NULL, 10); }

CRT size_t wcsspn(const wchar_t *text, const wchar_t *accepted)
{
	size_t length = 0;
	while (text[length] && wcschr(accepted, text[length]))
		++length;
	return length;
}

/* Blanks, a sign and a number as float_read takes it; no number reads nothing. The headers define wcstod inline, so the function has
 * a name of its own and is exported as wcstod. */
__asm__(".section .drectve\n\t.ascii \" -export:wcstod=raven_wcstod\"\n\t.text");
double raven_wcstod(const wchar_t *text, wchar_t **end)
{
	const wchar_t *at = text;
	int negative = 0;
	size_t used;
	while (*at == ' ' || (*at >= 9 && *at <= 13))
		++at;
	if (*at == '-' || *at == '+')
		negative = *at++ == '-';
	const double value = float_read(at, &used);
	if (end)
		*end = (wchar_t *)(used ? at + used : text);
	if (!used)
		return 0;
	/* Digits that make no number of the type: too large a one, or one so small that only zero is left. */
	const wchar_t dot = decimal_point();
	const int by_digits = whole_digit(*at) < 10 || *at == dot;
	int some = 0;
	const int hexadecimal = at[0] == '0' && (at[1] | 32) == 'x';
	for (const wchar_t *digit = hexadecimal ? at + 2 : at; digit < at + used && (*digit == dot || whole_digit(*digit) < (hexadecimal ? 16 : 10)); ++digit)
		some |= *digit != '0' && *digit != dot;
	if (by_digits && (value == float_infinity() || (value == 0 && some)))
		*_errno() = 34;
	return negative ? -value : value;
}

/* wcstod narrowed to a float. */
__asm__(".section .drectve\n\t.ascii \" -export:wcstof=raven_wcstof\"\n\t.text");
float raven_wcstof(const wchar_t *text, wchar_t **end)
{
	return (float)raven_wcstod(text, end);
}

CRT int _wtoi(const wchar_t *text) { return (int)wcstol(text, NULL, 10); }

CRT long long _wtoi64(const wchar_t *text) { return _wcstoi64(text, NULL, 10); }

/* ---- heap ---- */
CRT void *malloc(size_t size)
{
	void *const block = HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
	if (!block)
		*_errno() = 12;
	return block;
}
CRT void *calloc(size_t count, size_t size)
{
	void *const block = size && count > (size_t)-1 / size ? NULL : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * size ? count * size : 1);
	if (!block)
		*_errno() = 12;
	return block;
}
CRT void free(void *block) { if (block) HeapFree(GetProcessHeap(), 0, block); }

CRT size_t _msize(void *block)
{
	EXPECT(block, (size_t)-1);
	return HeapSize(GetProcessHeap(), 0, block);
}

/* The CRT allocates from the process heap, so that is the heap it hands out. */
CRT intptr_t _get_heap_handle(void) { return (intptr_t)GetProcessHeap(); }

CRT void *realloc(void *block, size_t size)
{
	if (!block)
		return malloc(size);
	if (!size) {
		free(block);
		return NULL;
	}
	void *const moved = HeapReAlloc(GetProcessHeap(), 0, block, size);
	if (!moved)
		*_errno() = 12;
	return moved;
}

/* ---- program startup and termination ---- */
typedef void (__cdecl *initializer)(void);
typedef int (__cdecl *initializer_checked)(void);

static int argument_count;
static char **argument_vector;
static wchar_t **wide_argument_vector;
char **environment;
static int commode, fmode;

CRT int *__p___argc(void) { return &argument_count; }
CRT char ***__p___argv(void) { return &argument_vector; }
CRT wchar_t ***__p___wargv(void) { return &wide_argument_vector; }
CRT char ***__p__environ(void) { return &environment; }
CRT int *__p__commode(void) { return &commode; }
CRT int *__p__fmode(void) { return &fmode; }
CRT int _set_fmode(int mode)
{
	if (mode != 0x4000 && mode != 0x8000 && mode != 0x10000)
		return refuse(22);
	fmode = mode;
	return 0;
}
CRT void _set_app_type(int type) {}
/* Whether malloc calls the new handler when it fails, as operator new does; each call answers the setting it replaces. */
static int new_mode;
CRT int _set_new_mode(int mode)
{
	const int previous = new_mode;
	new_mode = mode;
	return previous;
}
CRT int _query_new_mode(void) { return new_mode; }
CRT void __setusermatherr(void *handler) {}
CRT int _crt_atexit(void (__cdecl *function)(void));

CRT void _initterm(initializer *begin, initializer *end)
{
	for (; begin < end; ++begin)
		if (*begin)
			(*begin)();
}

CRT int _initterm_e(initializer_checked *begin, initializer_checked *end)
{
	for (; begin < end; ++begin)
		if (*begin) {
			int result = (*begin)();
			if (result)
				return result;
		}
	return 0;
}

static int split_command_line(char *line, char **vector, char *store)
{
	int count = 0, quoted = 0;
	char *out = store;
	while (*line) {
		while (*line == ' ' || *line == '\t')
			++line;
		if (!*line)
			break;
		if (vector)
			vector[count] = out;
		++count;
		for (quoted = 0; *line && (quoted || (*line != ' ' && *line != '\t')); ++line) {
			if (*line == '"')
				quoted = !quoted;
			else if (out)
				*out++ = *line;
		}
		if (out)
			*out++ = 0;
	}
	return count;
}

CRT int _configure_narrow_argv(int mode)
{
	const char *line = GetCommandLineA();
	size_t length = strlen(line);
	int count;
	char *copy = malloc(length + 1), *store = malloc(length + 2);
	char **vector;
	if (!copy || !store)
		return 12;
	memcpy(copy, line, length + 1);
	count = split_command_line(copy, NULL, NULL);
	vector = malloc(((size_t)count + 1) * sizeof(char *));
	if (!vector)
		return 12;
	memcpy(copy, line, length + 1);
	split_command_line(copy, vector, store);
	vector[count] = NULL;
	argument_count = count;
	argument_vector = vector;
	free(copy);
	return 0;
}

CRT int _configure_wide_argv(int mode)
{
	const wchar_t *line = GetCommandLineW();
	size_t length = wcslen(line), count = 0, at = 0;
	wchar_t **vector = malloc((length / 2 + 2) * sizeof(wchar_t *));
	wchar_t *store = malloc((length + 2) * sizeof(wchar_t)), *out = store;
	int quoted;
	if (!vector || !store)
		return 12;
	while (line[at]) {
		while (line[at] == ' ' || line[at] == '\t')
			++at;
		if (!line[at])
			break;
		vector[count++] = out;
		for (quoted = 0; line[at] && (quoted || (line[at] != ' ' && line[at] != '\t')); ++at) {
			if (line[at] == '"')
				quoted = !quoted;
			else
				*out++ = line[at];
		}
		*out++ = 0;
	}
	vector[count] = NULL;
	argument_count = (int)count;
	wide_argument_vector = vector;
	return 0;
}

CRT int _initialize_narrow_environment(void)
{
	LPWCH block = GetEnvironmentStringsW(), at;
	size_t count = 0, index = 0;
	if (!block)
		return 0;
	for (at = block; *at; at += wcslen(at) + 1)
		++count;
	environment = malloc((count + 1) * sizeof(char *));
	for (at = block; *at && environment; at += wcslen(at) + 1) {
		int size = WideCharToMultiByte(CP_ACP, 0, at, -1, NULL, 0, NULL, NULL);
		environment[index] = malloc((size_t)size);
		if (environment[index])
			WideCharToMultiByte(CP_ACP, 0, at, -1, environment[index], size, NULL, NULL);
		++index;
	}
	if (environment)
		environment[index] = NULL;
	FreeEnvironmentStringsW(block);
	return 0;
}

CRT char **_get_initial_narrow_environment(void) { return environment; }

#define MAX_EXIT_FUNCTIONS 64
static void (__cdecl *exit_functions[MAX_EXIT_FUNCTIONS])(void);
static int exit_function_count;

CRT int _crt_atexit(void (__cdecl *function)(void))
{
	if (exit_function_count >= MAX_EXIT_FUNCTIONS)
		return -1;
	exit_functions[exit_function_count++] = function;
	return 0;
}

CRT int atexit(void (__cdecl *function)(void)) { return _crt_atexit(function); }

/* A module's own exit functions: the three pointers the module keeps, to the first function, past the last one and past the room made
 * for them. A library registers here what is to run when it is unloaded and runs the table as it detaches, so that nothing of it is
 * called once it is gone, as the functions of the program itself are at the end of the process. */
struct onexit_table {
	void (__cdecl **first)(void);
	void (__cdecl **last)(void);
	void (__cdecl **end)(void);
};

CRT int _initialize_onexit_table(struct onexit_table *table)
{
	if (!table)
		return -1;
	/* A table that already holds functions keeps them. */
	if (table->first == table->end)
		table->first = table->last = table->end = NULL;
	return 0;
}

CRT int _register_onexit_function(struct onexit_table *table, void (__cdecl *function)(void))
{
	if (!table)
		return -1;
	if (table->last == table->end) {
		const size_t count = (size_t)(table->last - table->first), room = count ? count * 2 : 8;
		void (__cdecl **grown)(void) = realloc(table->first, room * sizeof(*grown));
		if (!grown)
			return -1;
		table->first = grown;
		table->last = grown + count;
		table->end = grown + room;
	}
	*table->last++ = function;
	return 0;
}

CRT int _execute_onexit_table(struct onexit_table *table)
{
	if (!table)
		return -1;
	/* Last registered, first run; a function may register more, which run before those registered earlier. */
	while (table->first && table->last != table->first) {
		void (__cdecl *function)(void) = *--table->last;
		function();
	}
	free(table->first);
	table->first = table->last = table->end = NULL;
	return 0;
}

CRT void _cexit(void)
{
	while (exit_function_count)
		exit_functions[--exit_function_count]();
}

CRT void _c_exit(void) {}
CRT void _exit(int status) { ExitProcess((UINT)status); }
CRT void exit(int status) { _cexit(); ExitProcess((UINT)status); }
CRT void abort(void) { ExitProcess(3); }
CRT void __cdecl _assert(const char *expression, const char *file, unsigned line) { ExitProcess(3); }
/* What the runtime keeps for each thread. */
typedef struct {
	int error;
	unsigned long dos_error;
	/* Where strtok and its relatives go on. */
	char *token;
	wchar_t *wide_token;
	unsigned char *multibyte_token;
	/* The floating point exception a signal handler asks about, and the exception it came with. */
	int float_code;
	void *exception_pointers;
	/* The C++ throws under way, the objects that catch blocks hold, and what turns other exceptions into C++ ones. */
	int throwing;
	struct held_object *held;
	void *translator, *unexpected;
	/* The locale of the call that is given one, and the thread's own when it does not follow the program's. */
	const crt_locale *borrowed_locale, *own_locale;
} ErrorState;

DWORD _tls_index;
static ErrorState error_template;
const IMAGE_TLS_DIRECTORY _tls_used __attribute__((section(".rdata$T"))) = {
	(ULONG_PTR)&error_template, (ULONG_PTR)&error_template + sizeof(error_template),
	(ULONG_PTR)&_tls_index, 0, 0, IMAGE_SCN_ALIGN_8BYTES
};

static ErrorState *thread_errors(void)
{
	ErrorState **slots;
#ifdef __x86_64__
	__asm__("movq %%gs:0x58,%0" : "=r"(slots));
#else
	__asm__("movl %%fs:0x2c,%0" : "=r"(slots));
#endif
	return slots[_tls_index];
}

CRT int *_errno(void) { return &thread_errors()->error; }
CRT unsigned long *__doserrno(void) { return &thread_errors()->dos_error; }
/* A function called with what it cannot take tells the program's handler; without one the call only fails. */
CRT void _invalid_parameter(const wchar_t *what, const wchar_t *function, const wchar_t *file, unsigned line, uintptr_t reserved);
CRT void _invalid_parameter_noinfo(void) { _invalid_parameter(NULL, NULL, NULL, 0, 0); }
CRT void _invalid_parameter_noinfo_noreturn(void)
{
	_invalid_parameter(NULL, NULL, NULL, 0, 0);
	ExitProcess(3);
}

/* ---- streams ---- */
/* The record is the size of msvcrt's FILE on x64 (48 bytes), so the table of standard streams is also the array that msvcrt
   programs index; the read buffer is allocated when a stream first reads. */
#define STREAM_BUFFER 4096
/* The fields sit where msvcrt's FILE keeps its own: programs built against msvcrt read and write through getc and putc macros that
   take the next byte at the pointer while the count stays above zero. The pointer is always null and the count zero here, so those
   macros call _filbuf and _flsbuf for every byte, and the index sits where msvcrt keeps the descriptor. */
typedef struct {
	char *macro_pointer;
	int macro_count;
	/* File streams: text mode translates CRLF, reads are buffered, the bytes of one character can be pushed back. */
	unsigned pushed;
	unsigned char *buffer;
	unsigned char pushed_count, end_of_file, error, writable;
	int index;
	HANDLE handle;
	unsigned buffer_length, buffer_position;
} Stream;
#ifdef __x86_64__
_Static_assert(sizeof(Stream) == 48, "a stream must have the size of msvcrt's FILE");
#endif

Stream streams[3] = {{.index = 0}, {.index = 1}, {.index = 2}};
/* A standard stream follows the process's standard handle until freopen puts a file of its own behind it. */
static BOOL standard_reopened[3];

CRT void *__acrt_iob_func(unsigned index)
{
	static const DWORD ids[3] = {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
	if (index > 2)
		return NULL;
	if (!standard_reopened[index]) {
		streams[index].index = (int)index;
		streams[index].handle = GetStdHandle(ids[index]);
	}
	return &streams[index];
}

static void stream_prepare_write(Stream *stream);
static BOOL stream_text(const Stream *stream);
static BOOL stream_shows_wide(const Stream *stream);
static BOOL stream_holds_units(const Stream *stream);

static int write_stream(Stream *stream, const char *bytes, size_t count)
{
	DWORD written;
	if (!stream || !count)
		return 0;
	stream_prepare_write(stream);
	if (stream_shows_wide(stream))
		return WriteConsoleW(stream->handle, bytes, (DWORD)count / 2, &written, NULL) ? (int)count : -1;
	if (stream_text(stream) && !stream_holds_units(stream)) {
		/* Text mode writes each line feed as a carriage return and a line feed. */
		char chunk[1024];
		size_t done = 0;
		while (done < count) {
			size_t used = 0;
			while (done < count && used + 2 <= sizeof chunk) {
				if (bytes[done] == '\n')
					chunk[used++] = '\r';
				chunk[used++] = bytes[done++];
			}
			if (!WriteFile(stream->handle, chunk, (DWORD)used, &written, NULL) || written != used) {
				stream->error = 1;
				return -1;
			}
		}
		return (int)count;
	}
	return WriteFile(stream->handle, bytes, (DWORD)count, &written, NULL) ? (int)written : -1;
}

CRT size_t fwrite(const void *data, size_t size, size_t count, void *stream)
{
	int written = write_stream(stream, data, size * count);
	return written < 0 || !size ? 0 : (size_t)written / size;
}

CRT int fputs(const char *text, void *stream) { return write_stream(stream, text, strlen(text)) < 0 ? -1 : 0; }
CRT int fputc(int c, void *stream) { char byte = (char)c; return write_stream(stream, &byte, 1) == 1 ? (unsigned char)c : -1; }
CRT int putchar(int c) { return fputc(c, __acrt_iob_func(1)); }
CRT int puts(const char *text) { return fputs(text, __acrt_iob_func(1)) < 0 || putchar('\n') < 0 ? -1 : 0; }
CRT int fflush(void *stream) { return 0; }
/* Streams write through to their descriptor, so there is never anything waiting to be flushed. */
CRT int _flushall(void) { return 0; }
CRT int _fileno(void *stream) { return stream ? ((Stream *)stream)->index : -1; }
static intptr_t descriptor_handle(int fd);
CRT intptr_t _get_osfhandle(int fd) { return descriptor_handle(fd); }

/* ---- formatted output ---- */
typedef struct {
	char *narrow;
	wchar_t *wide;
	size_t capacity, length;
	Stream *stream;
	char chunk[256];
	size_t chunk_length;
	/* The caller's _CRT_INTERNAL_PRINTF_* options, kept per call because threads format at the same time. */
	unsigned long long options;
	/* A format this formatter refuses (named and unnamed arguments mixed, an argument not named): the call fails with EINVAL. */
	int invalid;
	/* Whether what is printed comes in wide characters, which a stream has in its own form, and a character that has none there. */
	int wide_format, lost;
} Sink;

static void sink_flush(Sink *sink)
{
	if (sink->stream && sink->chunk_length)
		write_stream(sink->stream, sink->chunk, sink->chunk_length);
	sink->chunk_length = 0;
}

/* A wide character in the form its stream keeps, which takes no more bytes than this; -1 when it has none there. */
#define WIDE_FORM 8
static int encode_wide(Stream *stream, wchar_t c, char *bytes);

static void sink_put(Sink *sink, wchar_t c)
{
	if (sink->lost)
		return;
	if (sink->stream && sink->wide_format) {
		if (sink->chunk_length + WIDE_FORM > sizeof sink->chunk)
			sink_flush(sink);
		const int size = encode_wide(sink->stream, c, sink->chunk + sink->chunk_length);
		if (size < 0) {
			sink->lost = 1;
			return;
		}
		sink->chunk_length += (size_t)size;
	} else if (sink->stream) {
		sink->chunk[sink->chunk_length++] = (char)c;
		if (sink->chunk_length == sizeof sink->chunk)
			sink_flush(sink);
	} else if (sink->length + 1 < sink->capacity) {
		if (sink->wide)
			sink->wide[sink->length] = c;
		else
			sink->narrow[sink->length] = (char)c;
	}
	++sink->length;
}

/* The characters of a text up to `most` of them; in bytes a lead byte counts together with the one behind it. */
static int count_argument(const void *argument, BOOL wide_argument, int most)
{
	const unsigned short *const classes = locale_now()->classes;
	int count = 0;
	if (wide_argument)
		return (int)wcsnlen(argument, (size_t)most);
	for (const unsigned char *at = argument; count < most && *at; ++count, ++at)
		at += classes[*at] & 0x8000 && at[1];
	return count;
}

/* Prints that many characters of a text in the other width. One that has no form there ends the printing with a failure. */
static BOOL put_converted(Sink *sink, const void *argument, BOOL wide_argument, int count)
{
	character_state state = {0};
	if (wide_argument)
		for (const wchar_t *at = argument; count--; ++at) {
			char bytes[8];
			const int size = narrow_character(bytes, *at, &state);
			if (size < 0) {
				sink->lost = 1;
				return FALSE;
			}
			for (int byte = 0; byte < size; ++byte)
				sink_put(sink, (unsigned char)bytes[byte]);
		}
	else
		/* Nothing is printed of a text with bytes that are none. */
		for (BOOL printing = FALSE; ; printing = TRUE) {
			const char *at = argument;
			for (int left = count; left-- && *at;) {
				wchar_t unit = 0;
				const int size = widen_character(&unit, at, strnlen(at, 4), &state);
				if (size <= 0) {
					sink->lost = 1;
					return FALSE;
				}
				if (printing)
					sink_put(sink, unit);
				at += size;
			}
			if (printing)
				break;
		}
	return TRUE;
}

/* A text of the program in a wide stream has a question mark for what the stream has no form for, where the format itself fails. */
static void sink_text(Sink *sink, wchar_t c)
{
	char bytes[WIDE_FORM];
	if (sink->stream && c >= 0x80 && encode_wide(sink->stream, c, bytes) < 0)
		c = '?';
	sink_put(sink, c);
}

static void pad(Sink *sink, int count, wchar_t c)
{
	while (count-- > 0)
		sink_put(sink, c);
}

/* Arguments a format names by position: at most as many as the Universal CRT takes. */
#define ARGUMENT_MAX 100
enum { KIND_NONE, KIND_INT, KIND_LONG_LONG, KIND_DOUBLE, KIND_POINTER };
typedef union { long long integer; double real; const void *pointer; } Argument;

/* Whether %n writes the count so far, which it does only when a program asks: a format from outside could write anywhere with it. */
static int counts_printed;

static int argument_kind(wchar_t spec, int size)
{
	if (spec == 'c' || spec == 'C')
		return KIND_INT;
	if (spec == 's' || spec == 'S' || spec == 'Z' || spec == 'p' || (spec == 'n' && counts_printed))
		return KIND_POINTER;
	if (spec == 'd' || spec == 'i' || spec == 'u' || spec == 'x' || spec == 'X' || spec == 'o')
		return size >= 2 ? KIND_LONG_LONG : KIND_INT;
	if (spec == 'f' || spec == 'F' || spec == 'e' || spec == 'E' || spec == 'g' || spec == 'G' || spec == 'a' || spec == 'A')
		return KIND_DOUBLE;
	return KIND_NONE;
}

/* The next argument in turn, read by its kind: on x86 a long long or a double takes two slots. */
static Argument next_argument(va_list *arguments, int kind)
{
	Argument value = {0};
	if (kind == KIND_INT)
		value.integer = va_arg(*arguments, int);
	else if (kind == KIND_LONG_LONG)
		value.integer = va_arg(*arguments, long long);
	else if (kind == KIND_DOUBLE)
		value.real = va_arg(*arguments, double);
	else if (kind == KIND_POINTER)
		value.pointer = va_arg(*arguments, const void *);
	return value;
}

/* Records the kind of the argument at a position (none when 0 or below); 0 when a spec names it with another kind. */
static int note_argument(unsigned char *kinds, int *highest, int at, int kind)
{
	if (at <= 0 || !kind)
		return 1;
	if (kinds[at] && kinds[at] != kind)
		return 0;
	kinds[at] = (unsigned char)kind;
	if (at > *highest)
		*highest = at;
	return 1;
}

/* One formatter serves narrow and wide formats; source characters are read through accessors. */

static int format(Sink *sink, const char *narrow_format, const wchar_t *wide_format, va_list arguments)
{
#define NEXT() (wide_format ? (wchar_t)*wide_format++ : (wchar_t)(unsigned char)*narrow_format++)
#define PEEK() (wide_format ? (wchar_t)*wide_format : (wchar_t)(unsigned char)*narrow_format)
/* After a '*', "n$" names the argument that gives the value; without it (-1) the next argument in turn gives it. */
#define STAR_POSITION(at) do { \
		at = -1; \
		if (PEEK() >= '0' && PEEK() <= '9') { \
			at = 0; \
			while (PEEK() >= '0' && PEEK() <= '9' && at <= ARGUMENT_MAX) \
				at = at * 10 + (NEXT() - '0'); \
			if (at < 1 || at > ARGUMENT_MAX || NEXT() != '$') \
				goto invalid; \
		} \
	} while (0)
	/* A format names all its arguments by position ("%2$s", "*3$") or none, as Microsoft's _p forms require. Named arguments come in
	 * any order and can repeat, so a first pass records each one's kind and the arguments are then read in turn into a table. */
	const char *const narrow_start = narrow_format;
	const wchar_t *const wide_start = wide_format;
	unsigned char kinds[ARGUMENT_MAX + 1] = {0};
	Argument values[ARGUMENT_MAX + 1];
	int scanning = wide_format ? wcschr(wide_format, '$') != NULL : strchr(narrow_format, '$') != NULL, named = -1, highest = 0;
print:
	for (;;) {
		wchar_t c = PEEK();
		int left = 0, plus = 0, space = 0, zero = 0, alternate = 0, one_byte = 0, width = 0, precision = -1, size = 0;
		/* Positions of the arguments the spec formats and that give its width and precision. */
		int at = 0, width_at = 0, precision_at = 0;
		wchar_t spec;
		if (!c)
			break;
		NEXT();
		if (c != '%') {
			if (!scanning)
				sink_put(sink, c);
			continue;
		}
		/* A position (digits and '$') comes first; the flags and width follow it. */
		for (int positioned = 0;; positioned = 1) {
			for (;; NEXT()) {
				c = PEEK();
				if (c == '-') left = 1;
				else if (c == '+') plus = 1;
				else if (c == ' ') space = 1;
				else if (c == '0') zero = 1;
				else if (c == '#') alternate = 1;
				else break;
			}
			if (PEEK() == '*') {
				NEXT();
				STAR_POSITION(width_at);
			} else {
				while (PEEK() >= '0' && PEEK() <= '9')
					width = width * 10 + (NEXT() - '0');
			}
			if (positioned || PEEK() != '$')
				break;
			NEXT();
			at = width;
			width = 0;
			if (at < 1 || at > ARGUMENT_MAX)
				goto invalid;
		}
		if (PEEK() == '.') {
			NEXT();
			precision = 0;
			if (PEEK() == '*') {
				NEXT();
				STAR_POSITION(precision_at);
			} else {
				while (PEEK() >= '0' && PEEK() <= '9')
					precision = precision * 10 + (NEXT() - '0');
			}
		}
		for (;;) {
			c = PEEK();
			if (c == 'l') { NEXT(); size = PEEK() == 'l' ? (NEXT(), 2) : 1; }
			else if (c == 'h') { NEXT(); size = -1; if (PEEK() == 'h') { NEXT(); one_byte = !(sink->options & PRINT_OLDER_DIGITS); } }
			else if (c == 'w') { NEXT(); size = 3; }
			else if (c == 'j') { NEXT(); size = 2; }
			/* z, t and a bare I take the width of a pointer; L (long double) is a double, as on Microsoft's compiler. */
			else if (c == 'z' || c == 't') { NEXT(); size = sizeof(void *) == 8 ? 2 : 0; }
			else if (c == 'L') NEXT();
			else if (c == 'I') {
				NEXT();
				if (PEEK() == '6') { NEXT(); NEXT(); size = 2; }
				else if (PEEK() == '3') { NEXT(); NEXT(); }
				else size = sizeof(void *) == 8 ? 2 : 0;
			} else break;
		}
		spec = NEXT();
		if (!spec)
			break;
		const int kind = argument_kind(spec, size);
		if (kind || width_at || precision_at) {
			const int by_position = at > 0;
			if ((named >= 0 && named != by_position) || (width_at && (width_at > 0) != by_position) ||
				(precision_at && (precision_at > 0) != by_position))
				goto invalid;
			named = by_position;
		}
		if (scanning) {
			if (!note_argument(kinds, &highest, at, kind) || !note_argument(kinds, &highest, width_at, KIND_INT) ||
				!note_argument(kinds, &highest, precision_at, KIND_INT))
				goto invalid;
			continue;
		}
		if (width_at) {
			width = width_at > 0 ? (int)values[width_at].integer : va_arg(arguments, int);
			if (width < 0)
				left = 1, width = -width;
		}
		if (precision_at)
			precision = precision_at > 0 ? (int)values[precision_at].integer : va_arg(arguments, int);
		const Argument operand = at && kind ? values[at] : next_argument(&arguments, kind);
		if (spec == '%') {
			sink_put(sink, '%');
		} else if (spec == 'c' || spec == 'C') {
			const wchar_t value = (wchar_t)operand.integer;
			int wide_argument = size == 1 || size == 3 || (spec == 'c' ? wide_format != NULL : wide_format == NULL);
			if (size == -1 || (!size && spec == 'c' && wide_format && !(sink->options & 4)))
				wide_argument = 0;
			else if (!size && wide_format && !(sink->options & 4))
				wide_argument = 1;
			char bytes[8] = {(char)value};
			wchar_t unit = value;
			int units = 1;
			if (wide_argument && !wide_format) {
				character_state state = {0};
				units = narrow_character(bytes, value, &state);
			} else if (!wide_argument && wide_format) {
				character_state state = {0};
				units = widen_character(&unit, bytes, 1, &state) < 0 ? 0 : 1;
			}
			/* A character without a form in the other width leaves nothing, not even the room it asks for. */
			if (units <= 0)
				continue;
			pad(sink, left ? 0 : width - units, ' ');
			for (int at = 0; at < units; ++at)
				sink_put(sink, wide_format ? unit : (unsigned char)bytes[at]);
			pad(sink, left ? width - units : 0, ' ');
		} else if (spec == 's' || spec == 'S' || spec == 'Z') {
			/* %s follows the format's width, %S the opposite; %ls and %hs force one. */
			int wide_argument = size == 1 || size == 3 || (spec == 's' ? wide_format != NULL : wide_format == NULL);
			/* Without the legacy wide specifier option a wide format follows ISO C: %s is a narrow string and %S a wide one. */
			if (size == 0 && spec == 's' && wide_format && !(sink->options & 4))
				wide_argument = 0;
			else if (size == 0 && spec == 'S' && wide_format && !(sink->options & 4))
				wide_argument = 1;
			const void *argument = operand.pointer;
			size_t length = 0, index;
			if (size == -1)
				wide_argument = 0;
			if (!argument)
				argument = wide_argument ? (const void *)L"(null)" : (const void *)"(null)";
			if (wide_argument != (wide_format != NULL)) {
				const int count = count_argument(argument, wide_argument, precision < 0 ? 0x7fffffff : precision);
				pad(sink, left ? 0 : width - count, ' ');
				if (!put_converted(sink, argument, wide_argument, count))
					return -1;
				pad(sink, left ? width - count : 0, ' ');
				continue;
			}
			while ((precision < 0 || (int)length < precision) && (wide_argument ? ((const wchar_t *)argument)[length] : ((const unsigned char *)argument)[length]))
				++length;
			pad(sink, left ? 0 : width - (int)length, ' ');
			for (index = 0; index < length; ++index)
				wide_argument ? sink_text(sink, ((const wchar_t *)argument)[index]) : sink_put(sink, ((const unsigned char *)argument)[index]);
			pad(sink, left ? width - (int)length : 0, ' ');
		} else if (spec == 'd' || spec == 'i' || spec == 'u' || spec == 'x' || spec == 'X' || spec == 'o' || spec == 'p') {
			unsigned long long value;
			int negative = 0, radix = spec == 'x' || spec == 'X' || spec == 'p' ? 16 : spec == 'o' ? 8 : 10;
			char digits[72];
			int count = 0, total;
			const char *alphabet = spec == 'x' ? "0123456789abcdef" : "0123456789ABCDEF";
			if (spec == 'p') {
				value = (unsigned long long)(ULONG_PTR)operand.pointer;
				precision = 2 * (int)sizeof(void *);
			} else if (spec == 'd' || spec == 'i') {
				long long signed_value = operand.integer;
				if (size == -1)
					signed_value = one_byte ? (signed char)signed_value : (short)signed_value;
				negative = signed_value < 0;
				value = negative ? 0ULL - (unsigned long long)signed_value : (unsigned long long)signed_value;
			} else {
				value = size >= 2 ? (unsigned long long)operand.integer : (unsigned)operand.integer;
				if (size == -1)
					value &= one_byte ? 0xff : 0xffff;
			}
			const int with_sign = spec == 'd' || spec == 'i', marked = alternate && radix == 16 && (spec == 'p' ? (sink->options & PRINT_OLDER_DIGITS) != 0 : value != 0);
			const int filled = value || precision;
			if (precision >= 0)
				zero = 0;
			if (!with_sign)
				plus = space = 0;
			while (value) {
				digits[count++] = alphabet[value % (unsigned)radix];
				value /= (unsigned)radix;
			}
			if (!count && filled)
				digits[count++] = '0';
			const int nought = alternate && radix == 8 && (!count || (digits[count - 1] != '0' && precision <= count));
			const int leading = (precision > count ? precision - count : 0) + nought;
			total = leading + count + (negative || plus || space ? 1 : 0) + (marked ? 2 : 0);
			if (!left && !zero)
				pad(sink, width - total, ' ');
			if (negative) sink_put(sink, '-');
			else if (plus) sink_put(sink, '+');
			else if (space) sink_put(sink, ' ');
			if (marked) {
				sink_put(sink, '0');
				sink_put(sink, spec == 'x' ? 'x' : 'X');
			}
			if (!left && zero)
				pad(sink, width - total, '0');
			pad(sink, leading, '0');
			while (count)
				sink_put(sink, (wchar_t)digits[--count]);
			if (left)
				pad(sink, width - total, ' ');
		} else if (spec == 'n' && counts_printed) {
			void *const out = (void *)operand.pointer;
			if (size >= 2)
				*(long long *)out = (long long)sink->length;
			else if (size == -1 && one_byte)
				*(char *)out = (char)sink->length;
			else if (size == -1)
				*(short *)out = (short)sink->length;
			else
				*(int *)out = (int)sink->length;
		} else if (spec == 'f' || spec == 'F' || spec == 'e' || spec == 'E' || spec == 'g' || spec == 'G' || spec == 'a' || spec == 'A') {
			double value = operand.real;
			float_bits parts = {value};
			const int negative = (int)(parts.bits >> 63), finite = ((parts.bits >> 52) & 0x7ff) != 0x7ff;
			const int upper = spec == 'F' || spec == 'E' || spec == 'G' || spec == 'A', powers = spec == 'a' || spec == 'A';
			const wchar_t dot = sink->wide || sink->wide_format ? decimal_point() : (unsigned char)*locale_now()->conventions.decimal_point;
			char text[FLOAT_DIGITS + 340];
			int count, total;
			if (negative)
				value = -value;
			if (finite || sink->options & PRINT_OLDER_DIGITS)
				count = float_text(text, finite ? value : operand.real, spec, precision, alternate, sink->options);
			else {
				/* The Universal CRT's names for infinity and nan, and the quiet nan with its sign bit is the indefinite one. */
				const char *name = parts.bits & 0xfffffffffffffULL ? (negative && !(parts.bits & 0x7ffffffffffffULL) ? "nan(ind)" :
					(parts.bits & 0x8000000000000ULL) ? "nan" : "nan(snan)") : "inf";
				for (count = 0; *name; ++name) {
					text[count++] = upper && *name >= 'a' ? (char)(*name - 32) : *name;
				}
				/* The point a format asks for goes behind the first character, whatever that is, and be it the sign. */
				if (alternate && !precision && spec != 'g' && spec != 'G') {
					const int at = negative ? 0 : 1;
					for (int from = count++; from > at; --from)
						text[from] = text[from - 1];
					text[at] = '.';
				}
				zero = 0;
			}
			total = count + (negative || plus || space ? 1 : 0);
			if (!left && !zero)
				pad(sink, width - total, ' ');
			if (negative) sink_put(sink, '-');
			else if (plus) sink_put(sink, '+');
			else if (space) sink_put(sink, ' ');
			/* Zeros that fill the width stand behind the 0x. */
			const int marked = powers && finite ? 2 : 0;
			for (int at = 0; at < marked; ++at)
				sink_put(sink, (wchar_t)text[at]);
			if (!left && zero)
				pad(sink, width - total, '0');
			for (int at = marked; at < count; ++at)
				sink_put(sink, text[at] == '.' ? dot : (wchar_t)text[at]);
			if (left)
				pad(sink, width - total, ' ');
		} else {
			sink_put(sink, '%');
			sink_put(sink, spec);
		}
	}
	if (scanning) {
		/* Every argument up to the last one named must be named, or its slot is not known. */
		for (int at = 1; at <= highest; ++at) {
			if (!kinds[at])
				goto invalid;
			values[at] = next_argument(&arguments, kinds[at]);
		}
		scanning = 0;
		narrow_format = narrow_start, wide_format = wide_start;
		goto print;
	}
#undef NEXT
#undef PEEK
#undef STAR_POSITION
	return (int)sink->length;
invalid:
	sink->invalid = 1;
	return -1;
}

static int finish(Sink *sink)
{
	if (sink->stream)
		sink_flush(sink);
	else if (sink->capacity) {
		size_t at = sink->length < sink->capacity ? sink->length : sink->capacity - 1;
		if (sink->wide)
			sink->wide[at] = 0;
		else
			sink->narrow[at] = 0;
	}
	if (sink->invalid) {
		*_errno() = 22;
		return -1;
	}
	return sink->lost ? -1 : (int)sink->length;
}

CRT int __stdio_common_vfprintf(unsigned long long options, void *stream, const char *text, void *locale, va_list arguments)
{
	Sink sink = {0};
	if (!text)
		return -1;
	sink.options = options;
	sink.stream = stream;
	return UNDER(locale, (format(&sink, text, NULL, arguments), finish(&sink)));
}

CRT int __stdio_common_vfwprintf(unsigned long long options, void *stream, const wchar_t *text, void *locale, va_list arguments)
{
	Sink sink = {0};
	if (!text)
		return -1;
	sink.options = options;
	sink.stream = stream;
	sink.wide_format = 1;
	return UNDER(locale, (format(&sink, NULL, text, arguments), finish(&sink)));
}

CRT int __stdio_common_vsprintf(unsigned long long options, char *buffer, size_t count, const char *text, void *locale, va_list arguments)
{
	Sink sink = {0};
	if (!text)
		return -1;
	sink.options = options;
	sink.narrow = buffer;
	sink.capacity = count;
	return UNDER(locale, (format(&sink, text, NULL, arguments), finish(&sink)));
}

CRT int __stdio_common_vswprintf(unsigned long long options, wchar_t *buffer, size_t count, const wchar_t *text, void *locale, va_list arguments)
{
	Sink sink = {0};
	if (!text)
		return -1;
	sink.options = options;
	sink.wide = buffer;
	sink.capacity = count;
	sink.wide_format = 1;
	return UNDER(locale, (format(&sink, NULL, text, arguments), finish(&sink)));
}

CRT int __stdio_common_vsnprintf_s(unsigned long long options, char *buffer, size_t size, size_t count, const char *text, void *locale, va_list arguments)
{
	return __stdio_common_vsprintf(options, buffer, count < size ? count + 1 : size, text, locale, arguments);
}

static void msvcrt_attach(void);

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		msvcrt_attach();
	return TRUE;
}

#include "ucrtbase_io.c"
#include "ucrtbase_locale.c"
#include "ucrtbase_letters.c"
#include "ucrtbase_scan.c"
#include "ucrtbase_legacy.c"
#include "ucrtbase_msvcrt.c"
#include "ucrtbase_cpp.c"
#include "ucrtbase_cxx.c"
#include "ucrtbase_compressed.c"
#include "ucrtbase_more.c"
#include "ucrtbase_fiber.c"
#include "ucrtbase_office.c"
#include "ucrtbase_vc2022.c"
#include "ucrtbase_multibyte.c"
#include "ucrtbase_process.c"
#include "ucrtbase_math.c"
#include "ucrtbase_text.c"
#include "ucrtbase_rtti.c"
#include "ucrtbase_formats.c"
#include "ucrtbase_older.c"
#include "ucrtbase_visual.c"
#include "ucrtbase_names.c"
#include "ucrtbase_undecorate.c"
