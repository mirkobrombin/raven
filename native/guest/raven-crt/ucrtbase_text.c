/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The rest of the text, number and memory functions, and of what a program asks the runtime about itself: fills, bounded collation, error
 * messages, rotations, tables with their own context, aligned blocks, and the handlers it keeps. Included by ucrtbase.c after the parts it
 * takes its helpers from. */

/* ---- fills ---- */

OWN(char *, _strnset)(char *text, int c, size_t count)
{
	for (char *at = text; count-- && *at; ++at)
		*at = (char)c;
	return text;
}

OWN(wchar_t *, _wcsnset)(wchar_t *text, wchar_t c, size_t count)
{
	for (wchar_t *at = text; count-- && *at; ++at)
		*at = c;
	return text;
}

OWN(char *, _strset)(char *text, int c) { return raven_crt__strnset(text, c, (size_t)-1); }
OWN(wchar_t *, _wcsset)(wchar_t *text, wchar_t c) { return raven_crt__wcsnset(text, c, (size_t)-1); }

/* The secure fills empty a buffer whose text does not end inside it. */
OWN(int, _strnset_s)(char *text, size_t size, int c, size_t count)
{
	if (!text || !size || strnlen(text, size) == size) {
		if (text && size)
			*text = 0;
		set_errno(22);
		return 22;
	}
	raven_crt__strnset(text, c, count);
	return 0;
}

OWN(int, _wcsnset_s)(wchar_t *text, size_t size, wchar_t c, size_t count)
{
	if (!text || !size || wcsnlen(text, size) == size) {
		if (text && size)
			*text = 0;
		set_errno(22);
		return 22;
	}
	raven_crt__wcsnset(text, c, count);
	return 0;
}

OWN(int, _wcsset_s)(wchar_t *text, size_t size, wchar_t c) { return raven_crt__wcsnset_s(text, size, c, (size_t)-1); }

/* ---- collation, which is the order of the codes here ---- */

OWN(int, _stricoll)(const char *a, const char *b) { return _stricmp(a, b); }
OWN(int, _strncoll)(const char *a, const char *b, size_t count) { return strncmp(a, b, count); }
OWN(int, _strnicoll)(const char *a, const char *b, size_t count) { return _strnicmp(a, b, count); }
OWN(int, _wcsncoll)(const wchar_t *a, const wchar_t *b, size_t count) { return wcsncmp(a, b, count); }
OWN(int, _wcsnicoll)(const wchar_t *a, const wchar_t *b, size_t count) { return _wcsnicmp(a, b, count); }
OWN(int, _mbsnbcoll)(const unsigned char *a, const unsigned char *b, size_t bytes) { return _mbsnbcmp(a, b, bytes); }
OWN(int, _mbsnbicoll)(const unsigned char *a, const unsigned char *b, size_t bytes) { return _mbsnbicmp(a, b, bytes); }

/* ---- characters ---- */

OWN(int, __isascii)(int c) { return (unsigned)c < 0x80; }
OWN(int, __toascii)(int c) { return c & 0x7f; }
OWN(int, __iscsymf)(int c) { return c == '_' || isalpha(c); }
OWN(int, __iscsym)(int c) { return c == '_' || isalnum(c); }
OWN(int, __iswcsymf)(wint_t c) { return c == '_' || iswalpha(c); }
OWN(int, __iswcsym)(wint_t c) { return c == '_' || iswalnum(c); }
/* The forms that take the letter's case for granted. */
OWN(int, _tolower)(int c) { return c - 'A' + 'a'; }
OWN(int, _toupper)(int c) { return c - 'a' + 'A'; }

OWN(int, wctob)(wint_t c)
{
	char bytes[4];
	const wchar_t wide = (wchar_t)c;
	BOOL replaced = FALSE;
	if (c == 0xffff)
		return -1;
	if (c < 0x80)
		return (int)c;
	return WideCharToMultiByte(CP_ACP, 0, &wide, 1, bytes, sizeof bytes, NULL, &replaced) == 1 && !replaced ? (unsigned char)bytes[0] : -1;
}

/* The two conversions a program can name: 1 to capitals, 2 to small letters. */
OWN(unsigned short, wctrans)(const char *name) { return !strcmp(name, "toupper") ? 1 : !strcmp(name, "tolower") ? 2 : 0; }
OWN(wint_t, towctrans)(wint_t c, unsigned short conversion) { return conversion == 1 ? towupper(c) : towlower(c); }

/* Text up to and including its end; the source pointer follows what was converted, and is cleared once all was. */
OWN(size_t, wcsrtombs)(char *to, const wchar_t **from, size_t count, void *state)
{
	size_t done = 0;
	for (const wchar_t *at = *from;; ++at) {
		char bytes[4];
		BOOL replaced = FALSE;
		const int size = !*at ? 1 : WideCharToMultiByte(CP_ACP, 0, at, 1, bytes, sizeof bytes, NULL, GetACP() == CP_UTF8 ? NULL : &replaced);
		if (size <= 0 || replaced) {
			if (to)
				*from = at;
			set_errno(42);
			return (size_t)-1;
		}
		if (to && done + (size_t)size > count) {
			*from = at;
			return done;
		}
		if (to)
			memcpy(to + done, *at ? bytes : "", (size_t)size);
		if (!*at) {
			if (to)
				*from = NULL;
			return done;
		}
		done += (size_t)size;
	}
}

/* ---- error messages ---- */

/* The message of the last error behind the program's own words, or alone, as a line. */
OWN(char *, _strerror)(const char *words)
{
	static char line[256];
	char *at = line, *const end = line + sizeof line - 2;
	const char *parts[] = {words && *words ? words : "", words && *words ? ": " : "", strerror(*_errno())};
	for (size_t part = 0; part < 3; ++part)
		for (const char *from = parts[part]; *from && at < end; ++from)
			*at++ = *from;
	*at++ = '\n';
	*at = 0;
	return line;
}

OWN(wchar_t *, _wcserror)(int code)
{
	static wchar_t text[128];
	_wcserror_s(text, 128, code);
	return text;
}

OWN(int, __wcserror_s)(wchar_t *buffer, size_t size, const wchar_t *words)
{
	const char *message = strerror(*_errno());
	const size_t length = words && *words ? wcslen(words) : 0, needed = (length ? length + 2 : 0) + strlen(message) + 2;
	if (!buffer || !size) {
		set_errno(22);
		return 22;
	}
	if (needed > size) {
		*buffer = 0;
		set_errno(34);
		return 34;
	}
	if (length) {
		memcpy(buffer, words, length * sizeof *buffer);
		buffer[length] = ':';
		buffer[length + 1] = ' ';
		buffer += length + 2;
	}
	while (*message)
		*buffer++ = (unsigned char)*message++;
	buffer[0] = '\n';
	buffer[1] = 0;
	return 0;
}

OWN(wchar_t *, __wcserror)(const wchar_t *words)
{
	static wchar_t text[256];
	return raven_crt___wcserror_s(text, 256, words) ? NULL : text;
}

OWN(void, _makepath)(char *path, const char *drive, const char *folder, const char *name, const char *extension)
{
	char *at = path;
	if (drive && *drive) {
		*at++ = *drive;
		*at++ = ':';
	}
	if (folder && *folder) {
		const size_t length = strlen(folder);
		memcpy(at, folder, length);
		at += length;
		if (at[-1] != '\\' && at[-1] != '/')
			*at++ = '\\';
	}
	for (; name && *name; ++name)
		*at++ = *name;
	if (extension && *extension && *extension != '.')
		*at++ = '.';
	for (; extension && *extension; ++extension)
		*at++ = *extension;
	*at = 0;
}

OWN(unsigned char *, _mbsdup)(const unsigned char *text) { return (unsigned char *)_strdup((const char *)text); }

/* ---- numbers ---- */

OWN(unsigned, _rotl)(unsigned value, int shift) { return value << (shift & 31) | value >> (-shift & 31); }
OWN(unsigned, _rotr)(unsigned value, int shift) { return value >> (shift & 31) | value << (-shift & 31); }
OWN(unsigned long long, _rotl64)(unsigned long long value, int shift) { return value << (shift & 63) | value >> (-shift & 63); }
OWN(unsigned long long, _rotr64)(unsigned long long value, int shift) { return value >> (shift & 63) | value << (-shift & 63); }
OWN(unsigned short, _byteswap_ushort)(unsigned short value) { return __builtin_bswap16(value); }
OWN(unsigned long, _byteswap_ulong)(unsigned long value) { return __builtin_bswap32(value); }
OWN(long long, _abs64)(long long value) { return value < 0 ? -value : value; }

typedef struct { long long quotient, remainder; } WideDivision;
OWN(WideDivision, lldiv)(long long value, long long by) { return (WideDivision){value / by, value % by}; }

OWN(double, wcstold)(const wchar_t *text, wchar_t **end) { return raven_wcstod(text, end); }

/* A long double here is Microsoft's, a double; this function alone makes the ten bytes of the older format. */
OWN(int, _atoldbl)(void *out, char *text)
{
	const double value = raven_strtod(text, NULL);
	__asm__ volatile("fldl %1\n\tfstpt %0" : "=m"(*(unsigned char(*)[10])out) : "m"(value));
	return value - value != 0 ? 3 : 0;
}

/* ---- tables ---- */

typedef int (__cdecl *compare_with)(void *, const void *, const void *);

OWN(void *, _lfind_s)(const void *key, const void *data, unsigned *count, size_t size, compare_with compare, void *context)
{
	for (unsigned at = 0; at < *count; ++at)
		if (!compare(context, key, (const char *)data + at * size))
			return (char *)data + at * size;
	return NULL;
}

/* The element that equals the key, which joins the table's end when none does. */
OWN(void *, _lsearch)(const void *key, void *data, unsigned *count, unsigned size, int (__cdecl *compare)(const void *, const void *))
{
	void *found = _lfind(key, data, count, size, compare);
	return found ? found : memcpy((char *)data + (size_t)(*count)++ * size, key, size);
}

/* ---- aligned blocks ---- */

/* The caller's bytes of an aligned block: its allocation's, less what comes before it. */
static size_t aligned_bytes(void *block)
{
	char *raw = ((char **)((uintptr_t)block & ~(uintptr_t)(sizeof(void *) - 1)))[-1];
	return HeapSize(GetProcessHeap(), 0, raw) - (size_t)((char *)block - raw);
}

static void *move_aligned(void *block, size_t size, size_t alignment, size_t offset)
{
	if (block && !size) {
		_aligned_free(block);
		return NULL;
	}
	void *moved = _aligned_offset_malloc(size, alignment, offset);
	if (moved && block) {
		const size_t old = aligned_bytes(block);
		memcpy(moved, block, old < size ? old : size);
		_aligned_free(block);
	}
	return moved;
}

OWN(void *, _aligned_offset_realloc)(void *block, size_t size, size_t alignment, size_t offset) { return move_aligned(block, size, alignment, offset); }

/* What a grown block gains is zero: all past the caller's old bytes, which the alignment's slack may exceed. */
OWN(void *, _aligned_offset_recalloc)(void *block, size_t count, size_t size, size_t alignment, size_t offset)
{
	if (size && count > (size_t)-1 / size) {
		set_errno(12);
		return NULL;
	}
	const size_t total = count * size, old = block ? _aligned_msize(block, alignment, offset) : 0;
	char *moved = move_aligned(block, total, alignment, offset);
	if (moved && old < total)
		memset(moved + old, 0, total - old);
	return moved;
}

OWN(void *, _aligned_recalloc)(void *block, size_t count, size_t size, size_t alignment)
{
	return raven_crt__aligned_offset_recalloc(block, count, size, alignment, 0);
}

/* ---- the program itself ---- */

static wchar_t *wide_program_path(void)
{
	static wchar_t path[MAX_PATH];
	if (!path[0])
		GetModuleFileNameW(NULL, path, MAX_PATH);
	return path;
}

OWN(int, _get_wpgmptr)(wchar_t **out)
{
	if (!out) {
		set_errno(22);
		return 22;
	}
	*out = wide_program_path();
	return 0;
}

OWN(wchar_t **, __p__wpgmptr)(void)
{
	static wchar_t *program;
	program = program ? program : wide_program_path();
	return &program;
}

OWN(char **, __p__pgmptr)(void)
{
	static char *program;
	if (!program)
		_get_pgmptr(&program);
	return &program;
}

OWN(char **, __p__acmdln)(void) { return &_acmdln; }
OWN(wchar_t **, __p__wcmdln)(void) { return &_wcmdln; }

OWN(int, _get_fmode)(int *mode)
{
	if (!mode) {
		set_errno(22);
		return 22;
	}
	*mode = *__p__fmode();
	return 0;
}

OWN(uintptr_t, __threadhandle)(void) { return (uintptr_t)GetCurrentThread(); }
OWN(unsigned long, __threadid)(void) { return GetCurrentThreadId(); }

OWN(int, _get_printf_count_output)(void) { return counts_printed; }
OWN(int, _set_printf_count_output)(int enable)
{
	const int previous = counts_printed;
	counts_printed = enable != 0;
	return previous;
}

/* The runtime chooses its instructions by itself, and says so. */
OWN(int, _get_FMA3_enable)(void) { return 0; }
OWN(int, _set_SSE2_enable)(int enable) { return enable != 0; }
OWN(void, _crt_debugger_hook)(int reserved) {}

/* ---- handlers ---- */

OWN(new_handler, _query_new_handler)(void) { return current_new_handler; }
OWN(terminate_handler, _get_terminate)(void) { return current_terminate_handler ? current_terminate_handler : abort; }
OWN(terminate_handler, _get_unexpected)(void)
{
	void *const own = thread_errors()->unexpected;
	return own ? (terminate_handler)own : terminate;
}
OWN(terminate_handler, set_unexpected)(terminate_handler handler)
{
	const terminate_handler previous = raven_crt__get_unexpected();
	thread_errors()->unexpected = (void *)handler;
	return previous;
}

OWN(terminate_handler, _get_purecall_handler)(void) { return purecall_handler; }
OWN(terminate_handler, _set_purecall_handler)(terminate_handler handler)
{
	const terminate_handler previous = purecall_handler;
	purecall_handler = handler;
	return previous;
}

OWN(invalid_parameter_handler, _get_thread_local_invalid_parameter_handler)(void)
{
	return invalid_parameter_slot == TLS_OUT_OF_INDEXES ? NULL : (invalid_parameter_handler)TlsGetValue(invalid_parameter_slot);
}

/* The signal an exception of the processor stands for: its handler runs once, and the program goes on where the exception left it. Without a
 * handler, or when the exception stands for none, it goes on to the next frame. */
static int exception_signal(unsigned long code, EXCEPTION_POINTERS *pointers)
{
	static const struct { unsigned long code; int signal, detail; } known[] = {{EXCEPTION_ACCESS_VIOLATION, 11, 0}, {EXCEPTION_ILLEGAL_INSTRUCTION, 4, 0},
		{EXCEPTION_PRIV_INSTRUCTION, 4, 0}, {EXCEPTION_FLT_DENORMAL_OPERAND, 8, 0x82}, {EXCEPTION_FLT_DIVIDE_BY_ZERO, 8, 0x83},
		{EXCEPTION_FLT_INEXACT_RESULT, 8, 0x86}, {EXCEPTION_FLT_INVALID_OPERATION, 8, 0x81}, {EXCEPTION_FLT_OVERFLOW, 8, 0x84},
		{EXCEPTION_FLT_STACK_CHECK, 8, 0x8a}, {EXCEPTION_FLT_UNDERFLOW, 8, 0x85}};
	ErrorState *const state = thread_errors();
	for (size_t at = 0; at < sizeof known / sizeof *known; ++at) {
		if (known[at].code != code)
			continue;
		const signal_handler handler = signal_handlers[known[at].signal];
		if (!handler)
			return EXCEPTION_CONTINUE_SEARCH;
		if (handler == (signal_handler)(ULONG_PTR)1)
			return EXCEPTION_CONTINUE_EXECUTION;
		void *const outer = state->exception_pointers;
		const int code_before = state->float_code;
		state->exception_pointers = pointers;
		state->float_code = known[at].detail;
		signal_handlers[known[at].signal] = NULL;
		/* The handler of floating point signals takes the kind of the exception besides. */
		((void (__cdecl *)(int, int))handler)(known[at].signal, known[at].detail);
		state->exception_pointers = outer;
		state->float_code = code_before;
		return EXCEPTION_CONTINUE_EXECUTION;
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

/* The filters that programs' startup code runs exceptions through. */
OWN(int, _XcptFilter)(unsigned long code, EXCEPTION_POINTERS *pointers) { return exception_signal(code, pointers); }
OWN(int, _seh_filter_exe)(unsigned long code, EXCEPTION_POINTERS *pointers) { return exception_signal(code, pointers); }

/* What a handler for floating point exceptions asks: which one it was, and the exception itself. */
OWN(int *, __fpecode)(void) { return &thread_errors()->float_code; }
OWN(void **, __pxcptinfoptrs)(void) { return &thread_errors()->exception_pointers; }
