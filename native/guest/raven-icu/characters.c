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
