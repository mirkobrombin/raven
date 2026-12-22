/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the C library's functions on narrow strings, as ntdll exports them for code without a C library of its own. */
#define _CRTIMP
#define __CRT__NO_INLINE
#include "ntdll_private.h"

#define SMALLEST_ERROR 22
#define RANGE_ERROR 34
#define TRUNCATED 80
#define TRUNCATE ((size_t)-1)

static char lower(char character)
{
	return character >= 'A' && character <= 'Z' ? character + 32 : character;
}

static char upper(char character)
{
	return character >= 'a' && character <= 'z' ? character - 32 : character;
}

NATIVE_C(size_t) strnlen(const char *text, size_t room)
{
	size_t count = 0;
	while (count < room && text[count])
		++count;
	return count;
}

NATIVE_C(char *) strcpy(char *target, const char *source)
{
	char *at = target;
	while ((*at++ = *source++))
		;
	return target;
}

NATIVE_C(char *) strcat(char *target, const char *source)
{
	char *at = target;
	while (*at)
		++at;
	while ((*at++ = *source++))
		;
	return target;
}

NATIVE_C(char *) strncpy(char *target, const char *source, size_t count)
{
	size_t index = 0;
	for (; index < count && source[index]; ++index)
		target[index] = source[index];
	for (; index < count; ++index)
		target[index] = 0;
	return target;
}

NATIVE_C(char *) strncat(char *target, const char *source, size_t count)
{
	char *at = target;
	while (*at)
		++at;
	while (count-- && *source)
		*at++ = *source++;
	*at = 0;
	return target;
}

/* The checked forms leave an empty string behind where the text does not fit, unless they were asked to cut it. */
static int copy_checked(char *target, size_t room, size_t start, const char *source, size_t count)
{
	if (!target || !room)
		return SMALLEST_ERROR;
	if (!source && count) {
		*target = 0;
		return SMALLEST_ERROR;
	}
	const size_t length = count ? strnlen(source, count) : 0;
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
static int copy_whole(char *target, size_t room, size_t start, const char *source)
{
	const int error = copy_checked(target, room, start, source, TRUNCATE);
	if (error != TRUNCATED)
		return error;
	*target = 0;
	return RANGE_ERROR;
}

static int append(char *target, size_t room, const char *source, size_t count, BOOL whole)
{
	const size_t start = target ? strnlen(target, room) : 0;
	if (target && room && start == room) {
		*target = 0;
		return SMALLEST_ERROR;
	}
	return whole ? copy_whole(target, room, start, source) : copy_checked(target, room, start, source, count);
}

NATIVE_C(int) strcpy_s(char *target, size_t room, const char *source) { return copy_whole(target, room, 0, source); }
NATIVE_C(int) strcat_s(char *target, size_t room, const char *source) { return append(target, room, source, 0, TRUE); }

NATIVE_C(int) strncpy_s(char *target, size_t room, const char *source, size_t count)
{
	return !target && !room && !count ? 0 : copy_checked(target, room, 0, source, count);
}

NATIVE_C(int) strncat_s(char *target, size_t room, const char *source, size_t count)
{
	return !target && !room && !count ? 0 : append(target, room, source, count, FALSE);
}

NATIVE_C(char *) strchr(const char *text, int character)
{
	for (;; ++text) {
		if (*text == (char)character)
			return (char *)text;
		if (!*text)
			return NULL;
	}
}

NATIVE_C(char *) strrchr(const char *text, int character)
{
	const char *last = NULL;
	do
		if (*text == (char)character)
			last = text;
	while (*text++);
	return (char *)last;
}

static BOOL one_of(char character, const char *set)
{
	while (*set && *set != character)
		++set;
	return *set != 0;
}

NATIVE_C(size_t) strspn(const char *text, const char *set)
{
	size_t count = 0;
	while (text[count] && one_of(text[count], set))
		++count;
	return count;
}

NATIVE_C(size_t) strcspn(const char *text, const char *set)
{
	size_t count = 0;
	while (text[count] && !one_of(text[count], set))
		++count;
	return count;
}

NATIVE_C(char *) strpbrk(const char *text, const char *set)
{
	text += strcspn(text, set);
	return *text ? (char *)text : NULL;
}

NATIVE_C(char *) strstr(const char *text, const char *part)
{
	for (;; ++text) {
		size_t count = 0;
		while (part[count] && text[count] == part[count])
			++count;
		if (!part[count])
			return (char *)text;
		if (!*text)
			return NULL;
	}
}

NATIVE_C(char *) strtok_s(char *text, const char *separators, char **state)
{
	if (!text && !(text = *state))
		return NULL;
	text += strspn(text, separators);
	if (!*text) {
		*state = text;
		return NULL;
	}
	char *end = text + strcspn(text, separators);
	*state = end;
	if (*end) {
		*end = 0;
		*state = end + 1;
	}
	return text;
}

static int compare_folded(const char *left, const char *right, size_t count)
{
	for (; count; --count, ++left, ++right) {
		const int difference = (int)(unsigned char)lower(*left) - (int)(unsigned char)lower(*right);
		if (difference || !*left)
			return difference;
	}
	return 0;
}

NATIVE_C(int) _stricmp(const char *left, const char *right) { return compare_folded(left, right, (size_t)-1); }
NATIVE_C(int) _strcmpi(const char *left, const char *right) { return compare_folded(left, right, (size_t)-1); }
NATIVE_C(int) _strnicmp(const char *left, const char *right, size_t count) { return compare_folded(left, right, count); }

NATIVE_C(char *) _strlwr(char *text)
{
	for (char *at = text; *at; ++at)
		*at = lower(*at);
	return text;
}

NATIVE_C(char *) _strupr(char *text)
{
	for (char *at = text; *at; ++at)
		*at = upper(*at);
	return text;
}

static int check_text(char *text, size_t room)
{
	if (!text)
		return SMALLEST_ERROR;
	if (strnlen(text, room) < room)
		return 0;
	if (room)
		*text = 0;
	return SMALLEST_ERROR;
}

NATIVE_C(int) _strlwr_s(char *text, size_t room)
{
	const int error = check_text(text, room);
	if (!error)
		_strlwr(text);
	return error;
}

NATIVE_C(int) _strupr_s(char *text, size_t room)
{
	const int error = check_text(text, room);
	if (!error)
		_strupr(text);
	return error;
}

/* Reads a number as strtol does; a value past `limit` stays there and `*over` says so. */
static ULONGLONG read_number(const char *text, char **end, int base, ULONGLONG limit, BOOL signed_value, BOOL *minus, BOOL *over)
{
	const char *at = text;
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
		const char character = upper(*at);
		const int digit = character >= '0' && character <= '9' ? character - '0' : character >= 'A' && character <= 'Z' ? character - 'A' + 10 : 36;
		if (digit >= base)
			break;
		if (value > (limit - digit) / base)
			*over = TRUE;
		else
			value = value * base + digit;
	}
	if (end)
		*end = (char *)(digits ? at : text);
	return *over ? limit : value;
}

NATIVE_C(long) strtol(const char *text, char **end, int base)
{
	BOOL minus, over;
	const ULONGLONG value = read_number(text, end, base, MAXLONG, TRUE, &minus, &over);
	return (long)(minus ? 0 - value : value);
}

NATIVE_C(unsigned long) strtoul(const char *text, char **end, int base)
{
	BOOL minus, over;
	const ULONGLONG value = read_number(text, end, base, MAXDWORD, FALSE, &minus, &over);
	return (unsigned long)(minus && !over ? 0 - value : value);
}

NATIVE_C(int) atoi(const char *text) { return (int)strtol(text, NULL, 10); }
NATIVE_C(long) atol(const char *text) { return strtol(text, NULL, 10); }

NATIVE_C(__int64) _atoi64(const char *text)
{
	BOOL minus, over;
	const ULONGLONG value = read_number(text, NULL, 10, MAXLONGLONG, TRUE, &minus, &over);
	return (__int64)(minus ? 0 - value : value);
}

/* The digits of a value from the end of a buffer; answers where they start. */
static char *write_number(char *end, ULONGLONG value, int base, BOOL minus)
{
	*--end = 0;
	do
		*--end = (char)"0123456789abcdefghijklmnopqrstuvwxyz"[value % base];
	while (value /= base);
	if (minus)
		*--end = '-';
	return end;
}

static char *put_number(char *text, ULONGLONG value, int base, BOOL minus)
{
	char digits[66];
	const char *start = write_number(digits + 66, minus ? 0 - value : value, base, minus);
	return memcpy(text, start, digits + 66 - start);
}

static int put_checked(char *text, size_t room, ULONGLONG value, int base, BOOL minus)
{
	char digits[66];
	if (!text || !room)
		return SMALLEST_ERROR;
	*text = 0;
	if (base < 2 || base > 36)
		return SMALLEST_ERROR;
	return copy_whole(text, room, 0, write_number(digits + 66, minus ? 0 - value : value, base, minus));
}

/* Only a decimal number has a sign; in other bases the bits are written. */
NATIVE_C(char *) _itoa(int value, char *text, int base) { return put_number(text, base == 10 ? (ULONGLONG)value : (ULONG)value, base, base == 10 && value < 0); }
NATIVE_C(int) _itoa_s(int value, char *text, size_t room, int base) { return put_checked(text, room, base == 10 ? (ULONGLONG)value : (ULONG)value, base, base == 10 && value < 0); }
NATIVE_C(char *) _ltoa(long value, char *text, int base) { return put_number(text, base == 10 ? (ULONGLONG)value : (ULONG)value, base, base == 10 && value < 0); }
NATIVE_C(int) _ltoa_s(long value, char *text, size_t room, int base) { return put_checked(text, room, base == 10 ? (ULONGLONG)value : (ULONG)value, base, base == 10 && value < 0); }
NATIVE_C(char *) _ultoa(unsigned long value, char *text, int base) { return put_number(text, value, base, FALSE); }
NATIVE_C(int) _ultoa_s(unsigned long value, char *text, size_t room, int base) { return put_checked(text, room, value, base, FALSE); }
NATIVE_C(char *) _i64toa(__int64 value, char *text, int base) { return put_number(text, (ULONGLONG)value, base, base == 10 && value < 0); }
NATIVE_C(int) _i64toa_s(__int64 value, char *text, size_t room, int base) { return put_checked(text, room, (ULONGLONG)value, base, base == 10 && value < 0); }
NATIVE_C(char *) _ui64toa(unsigned __int64 value, char *text, int base) { return put_number(text, value, base, FALSE); }
NATIVE_C(int) _ui64toa_s(unsigned __int64 value, char *text, size_t room, int base) { return put_checked(text, room, value, base, FALSE); }
