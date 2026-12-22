/* SPDX-License-Identifier: MIT */
#include "converter.h"

/* One character at a time between Unicode and the encodings. */

static INT put_word(char *bytes, UINT value, INT size, BOOL big)
{
	for (INT index = 0; index < size; ++index)
		bytes[big ? size - 1 - index : index] = (char)(value >> (8 * index));
	return size;
}

static UINT get_word(const BYTE *bytes, INT size, BOOL big)
{
	UINT value = 0;
	for (INT index = 0; index < size; ++index)
		value |= (UINT)bytes[big ? size - 1 - index : index] << (8 * index);
	return value;
}

static INT to_units(UChar32 c, UChar *units)
{
	if (c < 0x10000) {
		units[0] = (UChar)c;
		return 1;
	}
	units[0] = (UChar)(0xd800 + ((c - 0x10000) >> 10));
	units[1] = (UChar)(0xdc00 + ((c - 0x10000) & 0x3ff));
	return 2;
}

/* The upper half of a single-byte page, asked of the system once. */
static const UChar *page_table(UConverter *converter)
{
	if (converter->table)
		return converter->table;
	UChar *table = icu_alloc(128 * sizeof(UChar));
	if (!table)
		return NULL;
	for (INT index = 0; index < 128; ++index) {
		const char byte = (char)(0x80 + index);
		if (MultiByteToWideChar(converter->kind->page, MB_ERR_INVALID_CHARS, &byte, 1, &table[index], 1) != 1)
			table[index] = 0xffff;
	}
	return converter->table = table;
}

static INT encode_in_page(UConverter *converter, UChar32 c, char *bytes)
{
	UChar units[2];
	BOOL missing = FALSE;
	if (c < 0x80) {
		bytes[0] = (char)c;
		return 1;
	}
	if (converter->widest == 1) {
		const UChar *table = page_table(converter);
		for (INT index = 0; table && index < 128; ++index)
			if (table[index] == c && c != 0xffff) {
				bytes[0] = (char)(0x80 + index);
				return 1;
			}
		return 0;
	}
	const INT length = to_units(c, units);
	/* GB18030 has every character, and the system takes no question about a missing one. */
	if (converter->kind->page == 54936)
		return WideCharToMultiByte(converter->kind->page, 0, units, length, bytes, 8, NULL, NULL);
	const INT count = WideCharToMultiByte(converter->kind->page, WC_NO_BEST_FIT_CHARS, units, length, bytes, 8, NULL, &missing);
	return missing ? 0 : count;
}

INT encode_character(UConverter *converter, UChar32 c, char *bytes)
{
	const BOOL big = converter->kind->order == order_big;
	UChar units[2];
	switch (converter->kind->form) {
	case form_utf8:
		if (c < 0x80) {
			bytes[0] = (char)c;
			return 1;
		}
		const INT count = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
		for (INT index = count - 1; index; --index, c >>= 6)
			bytes[index] = (char)(0x80 | (c & 0x3f));
		bytes[0] = (char)((count == 2 ? 0xc0 : count == 3 ? 0xe0 : 0xf0) | c);
		return count;
	case form_utf16:
		if (to_units(c, units) == 2)
			put_word(bytes + 2, units[1], 2, big);
		put_word(bytes, units[0], 2, big);
		return c < 0x10000 ? 2 : 4;
	case form_utf32:
		return put_word(bytes, (UINT)c, 4, big);
	default:
		return encode_in_page(converter, c, bytes);
	}
}

/* The bytes after the first of a UTF-8 character narrow with it, so that no character has two forms and none is a surrogate. */
static INT decode_utf8(const BYTE *bytes, INT count, UChar32 *c)
{
	const BYTE first = bytes[0];
	if (first < 0x80) {
		*c = first;
		return 1;
	}
	if (first < 0xc2 || first > 0xf4)
		return -1;
	const INT length = first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
	UChar32 value = first & (0x7f >> length);
	for (INT index = 1; index < length; ++index) {
		if (index == count)
			return 0;
		const BYTE low = index > 1 ? 0x80 : first == 0xe0 ? 0xa0 : first == 0xf0 ? 0x90 : 0x80;
		const BYTE high = index > 1 ? 0xbf : first == 0xed ? 0x9f : first == 0xf4 ? 0x8f : 0xbf;
		if (bytes[index] < low || bytes[index] > high)
			return -index;
		value = value << 6 | (bytes[index] & 0x3f);
	}
	*c = value;
	return length;
}

static INT decode_wide(UConverter *converter, const BYTE *bytes, INT count, UChar32 *c)
{
	const INT size = converter->kind->form == form_utf16 ? 2 : 4;
	if (count < size)
		return 0;
	if (converter->read_order == order_marked) {
		/* Without a mark the high byte comes first. */
		const BOOL little = get_word(bytes, size, FALSE) == 0xfeff, big = get_word(bytes, size, TRUE) == 0xfeff;
		converter->read_order = little ? order_little : order_big;
		if (little || big) {
			*c = U_SENTINEL;
			return size;
		}
	}
	const BOOL big = converter->read_order == order_big;
	const UINT value = get_word(bytes, size, big);
	*c = (UChar32)value;
	if (size == 4)
		return value > 0x10ffff || (value >= 0xd800 && value < 0xe000) ? -4 : 4;
	if (value < 0xd800 || value >= 0xe000)
		return 2;
	if (value >= 0xdc00)
		return -2;
	if (count < 4)
		return 0;
	const UINT low = get_word(bytes + 2, 2, big);
	if (low < 0xdc00 || low >= 0xe000)
		return -2;
	*c = 0x10000 + (UChar32)((value - 0xd800) << 10 | (low - 0xdc00));
	return 4;
}

static INT decode_in_page(UConverter *converter, const BYTE *bytes, INT count, UChar32 *c, converter_reason *reason)
{
	const UINT page = converter->kind->page;
	UChar units[2];
	INT length = 1;
	if (bytes[0] < 0x80) {
		*c = bytes[0];
		return 1;
	}
	if (converter->widest == 1) {
		const UChar *table = page_table(converter);
		*c = table ? table[bytes[0] - 0x80] : 0xffff;
		if (*c != 0xffff)
			return 1;
		*reason = reason_unassigned;
		return -1;
	}
	for (INT index = 0; index + 1 < (INT)sizeof converter->leads && converter->leads[index]; index += 2)
		if (bytes[0] >= converter->leads[index] && bytes[0] <= converter->leads[index + 1])
			length = 2;
	if (page == 54936 && bytes[0] >= 0x81 && bytes[0] <= 0xfe)
		length = count > 1 && bytes[1] >= 0x30 && bytes[1] <= 0x39 ? 4 : 2;
	if (count < length)
		return 0;
	const INT got = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, (const char *)bytes, length, units, 2);
	if (got == 1 || (got == 2 && units[0] >= 0xd800 && units[0] < 0xdc00)) {
		*c = icu_at(units, got, 0, NULL);
		return length;
	}
	/* A second byte that is a character by itself was not meant to end this one. */
	if (length > 1 && bytes[1] < 0x40)
		return -1;
	*reason = length > 1 ? reason_unassigned : reason_illegal;
	return -length;
}

INT decode_character(UConverter *converter, const BYTE *bytes, INT count, UChar32 *c, converter_reason *reason)
{
	*reason = reason_illegal;
	switch (converter->kind->form) {
	case form_utf8:
		return decode_utf8(bytes, count, c);
	case form_utf16:
	case form_utf32:
		return decode_wide(converter, bytes, count, c);
	default:
		return decode_in_page(converter, bytes, count, c, reason);
	}
}
