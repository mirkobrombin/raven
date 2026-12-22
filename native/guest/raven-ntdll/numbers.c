/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: numbers as text and back, identifiers, random numbers, checksums and the arithmetic of 32-bit programs. */
#include "ntdll_private.h"

#undef RtlCompareMemory

static BOOL known_base(ULONG base)
{
	return !base || base == 2 || base == 8 || base == 10 || base == 16;
}

/* The digits of a value, from the end of `text`, which has room for 64; the first one's index. */
static int digits_of(ULONGLONG value, ULONG base, char text[64])
{
	int at = 64;
	if (!base)
		base = 10;
	do {
		const int digit = (int)(value % base);
		text[--at] = (char)(digit < 10 ? '0' + digit : 'A' + digit - 10);
	} while (value /= base);
	return at;
}

/* A number after blanks, with a sign and, when no base is given, a prefix that names one; it ends at the first other character. */
static NTSTATUS number_from(const WCHAR *text, SIZE_T length, ULONG base, ULONG *value)
{
	SIZE_T at = 0;
	BOOL negative = FALSE;
	ULONG total = 0;
	if (!known_base(base))
		return STATUS_INVALID_PARAMETER;
	if (!value)
		return STATUS_ACCESS_VIOLATION;
	while (at < length && text[at] && text[at] <= ' ')
		++at;
	if (at < length && (text[at] == '+' || text[at] == '-'))
		negative = text[at++] == '-';
	if (!base) {
		base = 10;
		if (at + 1 < length && text[at] == '0') {
			const WCHAR mark = text[at + 1];
			base = mark == 'b' ? 2 : mark == 'o' ? 8 : mark == 'x' ? 16 : 10;
			if (base != 10)
				at += 2;
		}
	}
	for (; at < length; ++at) {
		const WCHAR character = upper_character(text[at]);
		const ULONG digit = character >= '0' && character <= '9' ? character - '0' : character >= 'A' && character <= 'F' ? character - 'A' + 10 : 16;
		if (digit >= base)
			break;
		total = total * base + digit;
	}
	*value = negative ? 0 - total : total;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlCharToInteger(const char *text, ULONG base, ULONG *value)
{
	WCHAR wide[80];
	SIZE_T length = 0;
	while (*text && (BYTE)*text <= ' ')
		++text;
	while (length < ARRAYSIZE(wide) && text[length]) {
		wide[length] = (BYTE)text[length];
		++length;
	}
	return number_from(wide, length, base, value);
}

NATIVE(NTSTATUS) RtlUnicodeStringToInteger(const UNICODE_STRING *text, ULONG base, ULONG *value)
{
	return number_from(text->Buffer, text->Length / sizeof(WCHAR), base, value);
}

/* The terminator is written when there is room for it. */
NATIVE(NTSTATUS) RtlLargeIntegerToChar(const ULONGLONG *value, ULONG base, ULONG length, char *text)
{
	char digits[64];
	if (!known_base(base))
		return STATUS_INVALID_PARAMETER;
	const int first = digits_of(*value, base, digits);
	const ULONG count = 64 - first;
	if (count > length)
		return STATUS_BUFFER_OVERFLOW;
	if (!text)
		return STATUS_ACCESS_VIOLATION;
	CopyMemory(text, digits + first, count);
	if (count < length)
		text[count] = 0;
	return STATUS_SUCCESS;
}
