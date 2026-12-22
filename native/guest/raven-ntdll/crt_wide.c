/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the C library's functions on wide strings, as ntdll exports them for code without a C library of its own. */
#define _CRTIMP
#define __CRT__NO_INLINE
/* The headers declare the later form of it, with a state. */
#define wcstok wcstok_with_state
#include "ntdll_private.h"
#undef wcstok

#define SMALLEST_ERROR 22
#define RANGE_ERROR 34
#define TRUNCATED 80
#define TRUNCATE ((size_t)-1)

static WCHAR lower(WCHAR character)
{
	return character >= 'A' && character <= 'Z' ? character + 32 : character;
}

static WCHAR upper(WCHAR character)
{
	return character >= 'a' && character <= 'z' ? character - 32 : character;
}

NATIVE_C(size_t) wcsnlen(const WCHAR *text, size_t room)
{
	size_t count = 0;
	while (count < room && text[count])
		++count;
	return count;
}

NATIVE_C(WCHAR *) wcscpy(WCHAR *target, const WCHAR *source)
{
	WCHAR *at = target;
	while ((*at++ = *source++))
		;
	return target;
}

NATIVE_C(WCHAR *) wcscat(WCHAR *target, const WCHAR *source)
{
	WCHAR *at = target;
	while (*at)
		++at;
	wcscpy(at, source);
	return target;
}

NATIVE_C(WCHAR *) wcsncpy(WCHAR *target, const WCHAR *source, size_t count)
{
	size_t index = 0;
	for (; index < count && source[index]; ++index)
		target[index] = source[index];
	for (; index < count; ++index)
		target[index] = 0;
	return target;
}

NATIVE_C(WCHAR *) wcsncat(WCHAR *target, const WCHAR *source, size_t count)
{
	WCHAR *at = target;
	while (*at)
		++at;
	while (count-- && *source)
		*at++ = *source++;
	*at = 0;
	return target;
}

/* The checked forms leave an empty string behind where the text does not fit, unless they were asked to cut it. */
static int copy_checked(WCHAR *target, size_t room, size_t start, const WCHAR *source, size_t count)
{
	if (!target || !room)
		return SMALLEST_ERROR;
	if (!source && count) {
		*target = 0;
		return SMALLEST_ERROR;
	}
	const size_t length = count ? wcsnlen(source, count) : 0;
	const BOOL cut = count == TRUNCATE && length >= room - start;
	if (length >= room - start && !cut) {
		*target = 0;
		return RANGE_ERROR;
	}
	const size_t copied = cut ? room - start - 1 : length;
	CopyMemory(target + start, source, copied * sizeof *target);
	target[start + copied] = 0;
	return cut ? TRUNCATED : 0;
}

/* Without a count the whole string has to fit. */
static int copy_whole(WCHAR *target, size_t room, size_t start, const WCHAR *source)
{
	const int error = copy_checked(target, room, start, source, TRUNCATE);
	if (error != TRUNCATED)
		return error;
	*target = 0;
	return RANGE_ERROR;
}

static int append(WCHAR *target, size_t room, const WCHAR *source, size_t count, BOOL whole)
{
	const size_t start = target ? wcsnlen(target, room) : 0;
	if (target && room && start == room) {
		*target = 0;
		return SMALLEST_ERROR;
	}
	return whole ? copy_whole(target, room, start, source) : copy_checked(target, room, start, source, count);
}

NATIVE_C(int) wcscpy_s(WCHAR *target, size_t room, const WCHAR *source) { return copy_whole(target, room, 0, source); }
NATIVE_C(int) wcscat_s(WCHAR *target, size_t room, const WCHAR *source) { return append(target, room, source, 0, TRUE); }

NATIVE_C(int) wcsncpy_s(WCHAR *target, size_t room, const WCHAR *source, size_t count)
{
	return !target && !room && !count ? 0 : copy_checked(target, room, 0, source, count);
}

NATIVE_C(int) wcsncat_s(WCHAR *target, size_t room, const WCHAR *source, size_t count)
{
	return !target && !room && !count ? 0 : append(target, room, source, count, FALSE);
}

NATIVE_C(WCHAR *) wcschr(const WCHAR *text, WCHAR character)
{
	for (;; ++text) {
		if (*text == (WCHAR)character)
			return (WCHAR *)text;
		if (!*text)
			return NULL;
	}
}

NATIVE_C(WCHAR *) wcsrchr(const WCHAR *text, WCHAR character)
{
	const WCHAR *last = NULL;
	do
		if (*text == (WCHAR)character)
			last = text;
	while (*text++);
	return (WCHAR *)last;
}

static BOOL one_of(WCHAR character, const WCHAR *set)
{
	while (*set && *set != character)
		++set;
	return *set != 0;
}

NATIVE_C(size_t) wcsspn(const WCHAR *text, const WCHAR *set)
{
	size_t count = 0;
	while (text[count] && one_of(text[count], set))
		++count;
	return count;
}

NATIVE_C(size_t) wcscspn(const WCHAR *text, const WCHAR *set)
{
	size_t count = 0;
	while (text[count] && !one_of(text[count], set))
		++count;
	return count;
}

NATIVE_C(WCHAR *) wcspbrk(const WCHAR *text, const WCHAR *set)
{
	text += wcscspn(text, set);
	return *text ? (WCHAR *)text : NULL;
}

NATIVE_C(WCHAR *) wcsstr(const WCHAR *text, const WCHAR *part)
{
	for (;; ++text) {
		size_t count = 0;
		while (part[count] && text[count] == part[count])
			++count;
		if (!part[count])
			return (WCHAR *)text;
		if (!*text)
			return NULL;
	}
}

NATIVE_C(WCHAR *) wcstok_s(WCHAR *text, const WCHAR *separators, WCHAR **state)
{
	if (!text && !(text = *state))
		return NULL;
	text += wcsspn(text, separators);
	if (!*text) {
		*state = text;
		return NULL;
	}
	WCHAR *end = text + wcscspn(text, separators);
	*state = end;
	if (*end) {
		*end = 0;
		*state = end + 1;
	}
	return text;
}

/* The form of old, with a state of each thread's own. */
NATIVE_C(WCHAR *) wcstok(WCHAR *text, const WCHAR *separators)
{
	static DWORD slot = TLS_OUT_OF_INDEXES;
	if (slot == TLS_OUT_OF_INDEXES) {
		const DWORD made = TlsAlloc();
		if (InterlockedCompareExchange((LONG *)&slot, (LONG)made, (LONG)TLS_OUT_OF_INDEXES) != (LONG)TLS_OUT_OF_INDEXES)
			TlsFree(made);
	}
	WCHAR *state = TlsGetValue(slot), *token = wcstok_s(text, separators, &state);
	TlsSetValue(slot, state);
	return token;
}

NATIVE_C(int) wcscmp(const WCHAR *left, const WCHAR *right)
{
	while (*left && *left == *right) {
		++left;
		++right;
	}
	return *left < *right ? -1 : *left > *right;
}

static int compare_folded(const WCHAR *left, const WCHAR *right, size_t count)
{
	for (; count; --count, ++left, ++right) {
		const int difference = (int)(USHORT)lower(*left) - (int)(USHORT)lower(*right);
		if (difference || !*left)
			return difference;
	}
	return 0;
}

NATIVE_C(int) _wcsnicmp(const WCHAR *left, const WCHAR *right, size_t count) { return compare_folded(left, right, count); }

NATIVE_C(WCHAR *) _wcslwr(WCHAR *text)
{
	for (WCHAR *at = text; *at; ++at)
		*at = lower(*at);
	return text;
}

NATIVE_C(WCHAR *) _wcsupr(WCHAR *text)
{
	for (WCHAR *at = text; *at; ++at)
		*at = upper(*at);
	return text;
}

static int check_text(WCHAR *text, size_t room)
{
	if (!text)
		return SMALLEST_ERROR;
	if (wcsnlen(text, room) < room)
		return 0;
	if (room)
		*text = 0;
	return SMALLEST_ERROR;
}

NATIVE_C(int) _wcslwr_s(WCHAR *text, size_t room)
{
	const int error = check_text(text, room);
	if (!error)
		_wcslwr(text);
	return error;
}

NATIVE_C(int) _wcsupr_s(WCHAR *text, size_t room)
{
	const int error = check_text(text, room);
	if (!error)
		_wcsupr(text);
	return error;
}

/* Reads a number as strtol does; a value past `limit` stays there and `*over` says so. */
static ULONGLONG read_number(const WCHAR *text, WCHAR **end, int base, ULONGLONG limit, BOOL signed_value, BOOL *minus, BOOL *over)
{
	const WCHAR *at = text;
	ULONGLONG value = 0;
	int digits = 0;
	*over = FALSE;
	while (*at == ' ' || (*at >= 9 && *at <= 13))
		++at;
	*minus = *at == '-';
	if (*at == '-' || *at == '+')
		++at;
	if ((base == 0 || base == 16) && at[0] == '0' && (at[1] == 'x' || at[1] == 'X')) {
		at += 2;
		base = 16;
	} else if (!base) {
		base = *at == '0' ? 8 : 10;
	}
	if (signed_value && *minus)
		++limit;
	for (;; ++at, ++digits) {
		const WCHAR character = upper(*at);
		const int digit = character >= '0' && character <= '9' ? character - '0' : character >= 'A' && character <= 'Z' ? character - 'A' + 10 : 36;
		if (digit >= base)
			break;
		if (value > (limit - digit) / base)
			*over = TRUE;
		else
			value = value * base + digit;
	}
	if (end)
		*end = (WCHAR *)(digits ? at : text);
	return *over ? limit : value;
}

NATIVE_C(long) wcstol(const WCHAR *text, WCHAR **end, int base)
{
	BOOL minus, over;
	const ULONGLONG value = read_number(text, end, base, MAXLONG, TRUE, &minus, &over);
	return (long)(minus ? 0 - value : value);
}

NATIVE_C(unsigned long) wcstoul(const WCHAR *text, WCHAR **end, int base)
{
	BOOL minus, over;
	const ULONGLONG value = read_number(text, end, base, MAXDWORD, FALSE, &minus, &over);
	return (unsigned long)(minus && !over ? 0 - value : value);
}

NATIVE_C(__int64) _wcstoi64(const WCHAR *text, WCHAR **end, int base)
{
	BOOL minus, over;
	const ULONGLONG value = read_number(text, end, base, MAXLONGLONG, TRUE, &minus, &over);
	return (__int64)(minus ? 0 - value : value);
}

NATIVE_C(unsigned __int64) _wcstoui64(const WCHAR *text, WCHAR **end, int base)
{
	BOOL minus, over;
	const ULONGLONG value = read_number(text, end, base, ~0ULL, FALSE, &minus, &over);
	return minus && !over ? 0 - value : value;
}

NATIVE_C(int) _wtoi(const WCHAR *text) { return (int)wcstol(text, NULL, 10); }
NATIVE_C(long) _wtol(const WCHAR *text) { return wcstol(text, NULL, 10); }
NATIVE_C(__int64) _wtoi64(const WCHAR *text) { return _wcstoi64(text, NULL, 10); }

/* The digits of a value from the end of a buffer; answers where they start. */
static WCHAR *write_number(WCHAR *end, ULONGLONG value, int base, BOOL minus)
{
	*--end = 0;
	do
		*--end = L"0123456789abcdefghijklmnopqrstuvwxyz"[value % base];
	while (value /= base);
	if (minus)
		*--end = '-';
	return end;
}

static WCHAR *put_number(WCHAR *text, ULONGLONG value, int base, BOOL minus)
{
	WCHAR digits[66];
	return wcscpy(text, write_number(digits + 66, minus ? 0 - value : value, base, minus));
}

static int put_checked(WCHAR *text, size_t room, ULONGLONG value, int base, BOOL minus)
{
	WCHAR digits[66];
	if (!text || !room)
		return SMALLEST_ERROR;
	*text = 0;
	if (base < 2 || base > 36)
		return SMALLEST_ERROR;
	return copy_whole(text, room, 0, write_number(digits + 66, minus ? 0 - value : value, base, minus));
}

/* Only a decimal number has a sign; in other bases the bits are written. */
NATIVE_C(WCHAR *) _itow(int value, WCHAR *text, int base) { return put_number(text, base == 10 ? (ULONGLONG)value : (ULONG)value, base, base == 10 && value < 0); }
NATIVE_C(int) _itow_s(int value, WCHAR *text, size_t room, int base) { return put_checked(text, room, base == 10 ? (ULONGLONG)value : (ULONG)value, base, base == 10 && value < 0); }
NATIVE_C(WCHAR *) _ltow(long value, WCHAR *text, int base) { return put_number(text, base == 10 ? (ULONGLONG)value : (ULONG)value, base, base == 10 && value < 0); }
NATIVE_C(int) _ltow_s(long value, WCHAR *text, size_t room, int base) { return put_checked(text, room, base == 10 ? (ULONGLONG)value : (ULONG)value, base, base == 10 && value < 0); }
NATIVE_C(WCHAR *) _ultow(unsigned long value, WCHAR *text, int base) { return put_number(text, value, base, FALSE); }
NATIVE_C(int) _ultow_s(unsigned long value, WCHAR *text, size_t room, int base) { return put_checked(text, room, value, base, FALSE); }
NATIVE_C(WCHAR *) _i64tow(__int64 value, WCHAR *text, int base) { return put_number(text, (ULONGLONG)value, base, base == 10 && value < 0); }
NATIVE_C(int) _i64tow_s(__int64 value, WCHAR *text, size_t room, int base) { return put_checked(text, room, (ULONGLONG)value, base, base == 10 && value < 0); }
NATIVE_C(WCHAR *) _ui64tow(unsigned __int64 value, WCHAR *text, int base) { return put_number(text, value, base, FALSE); }
NATIVE_C(int) _ui64tow_s(unsigned __int64 value, WCHAR *text, size_t room, int base) { return put_checked(text, room, value, base, FALSE); }
