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

/* The precision may be 0, which stands for the greatest one. Digits past the scale are cut, and that is told. */
DBSTATUS text_to_numeric(const WCHAR *text, BYTE precision, BYTE scale, DB_NUMERIC *out)
{
	WCHAR digits[80];
	int count = 0, point = -1, exponent = 0, index, whole;
	BOOL negative = FALSE, below = FALSE, cut = FALSE;
	if (!precision)
		precision = 38;
	while (*text == ' ' || *text == '\t')
		++text;
	if (*text == '-' || *text == '+')
		negative = *text++ == '-';
	for (; (*text >= '0' && *text <= '9') || *text == '.'; ++text) {
		if (*text == '.') {
			if (point >= 0)
				return DBSTATUS_E_CANTCONVERTVALUE;
			point = count;
		} else if (count < 78 && (count || *text != '0' || point >= 0)) {
			digits[count++] = *text;
		} else if (count) {
			return DBSTATUS_E_DATAOVERFLOW;
		}
	}
	if (*text == 'e' || *text == 'E') {
		if (*++text == '-' || *text == '+')
			below = *text++ == '-';
		for (; *text >= '0' && *text <= '9' && exponent < 1000; ++text)
			exponent = exponent * 10 + (*text - '0');
	}
	while (*text == ' ')
		++text;
	if (*text)
		return DBSTATUS_E_CANTCONVERTVALUE;
	whole = (point < 0 ? count : point) + (below ? -exponent : exponent);
	ZeroMemory(out, sizeof *out);
	out->precision = precision;
	out->scale = scale;
	if (count && whole > precision - scale)
		return DBSTATUS_E_DATAOVERFLOW;
	for (index = min(whole, 0); index < whole + scale; ++index)
		if (!append_digit(out->val, index >= 0 && index < count ? digits[index] - '0' : 0))
			return DBSTATUS_E_DATAOVERFLOW;
	for (index = max(whole + scale, 0); index < count; ++index)
		cut |= digits[index] != '0';
	out->sign = !negative || is_zero(out->val);
	return cut ? DBSTATUS_S_TRUNCATED : DBSTATUS_S_OK;
}
