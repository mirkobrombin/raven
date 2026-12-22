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
	strcpy(at, source);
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
