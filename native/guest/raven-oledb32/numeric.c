/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven oledb32 component: the 128-bit numbers of databases, as text and back. */
#include "data.h"

/* Divides the number by ten and returns what is left. */
static int divide(BYTE *digits)
{
	unsigned rest = 0;
	int index;
	for (index = 15; index >= 0; --index) {
		rest = (rest << 8) | digits[index];
		digits[index] = (BYTE)(rest / 10);
		rest %= 10;
	}
	return (int)rest;
}

/* Multiplies by ten and adds a digit; FALSE when the number grows past what fits. */
static BOOL append_digit(BYTE *digits, unsigned digit)
{
	int index;
	for (index = 0; index < 16; ++index) {
		digit += digits[index] * 10u;
		digits[index] = (BYTE)digit;
		digit >>= 8;
	}
	return !digit;
}

static BOOL is_zero(const BYTE *digits)
{
	int index;
	for (index = 0; index < 16; ++index)
		if (digits[index])
			return FALSE;
	return TRUE;
}

void numeric_to_text(const DB_NUMERIC *value, WCHAR *out)
{
	WCHAR turned[48];
	BYTE left[16];
	int count = 0;
	const int scale = min(value->scale, 38);
	CopyMemory(left, value->val, sizeof left);
	while (!is_zero(left) || count <= scale)
		turned[count++] = (WCHAR)('0' + divide(left));
	if (!value->sign)
		*out++ = '-';
	while (count) {
		*out++ = turned[--count];
		if (count == scale && scale)
			*out++ = '.';
	}
	*out = 0;
}
