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
