/* SPDX-License-Identifier: MIT */
#include "converter.h"

/* The two directions of a conversion, and the callbacks that decide about characters that have no counterpart. */

/* Puts code units where the arguments say, or keeps them in the converter when there is no room. */
static void put_units(to_unicode_args *args, const UChar *units, INT length, INT offset, UErrorCode *status)
{
	UConverter *converter = args->converter;
	for (INT index = 0; index < length; ++index) {
		if (args->target < args->target_limit) {
			*args->target++ = units[index];
			if (args->offsets)
				*args->offsets++ = offset;
			continue;
		}
		if (converter->units_left_count < (INT)ARRAYSIZE(converter->units_left))
			converter->units_left[converter->units_left_count++] = units[index];
		*status = U_BUFFER_OVERFLOW_ERROR;
	}
}

static void put_bytes(from_unicode_args *args, const char *bytes, INT length, INT offset, UErrorCode *status)
{
	UConverter *converter = args->converter;
	for (INT index = 0; index < length; ++index) {
		if (args->target < args->target_limit) {
			*args->target++ = bytes[index];
			if (args->offsets)
				*args->offsets++ = offset;
			continue;
		}
		if (converter->bytes_left_count < (INT)sizeof converter->bytes_left)
			converter->bytes_left[converter->bytes_left_count++] = bytes[index];
		*status = U_BUFFER_OVERFLOW_ERROR;
	}
}

ICU(void) ucnv_cbToUWriteUChars(to_unicode_args *args, const UChar *units, INT length, INT offset, UErrorCode *status)
{
	if (!U_FAILED(*status))
		put_units(args, units, length, offset, status);
}

ICU(void) ucnv_cbToUWriteSub(to_unicode_args *args, INT offset, UErrorCode *status)
{
	static const UChar unknown = 0xfffd;
	ucnv_cbToUWriteUChars(args, &unknown, 1, offset, status);
}

ICU(void) ucnv_cbFromUWriteBytes(from_unicode_args *args, const char *bytes, INT length, INT offset, UErrorCode *status)
{
	if (!U_FAILED(*status))
		put_bytes(args, bytes, length, offset, status);
}

ICU(void) ucnv_cbFromUWriteSub(from_unicode_args *args, INT offset, UErrorCode *status)
{
	ucnv_cbFromUWriteBytes(args, args->converter->substitute, args->converter->substitute_length, offset, status);
}

/* Text a callback has in place of a character, which itself has to exist in the encoding. */
ICU(void) ucnv_cbFromUWriteUChars(from_unicode_args *args, const UChar **source, const UChar *limit, INT offset, UErrorCode *status)
{
	while (!U_FAILED(*status) && *source < limit) {
		char bytes[8];
		INT next;
		const UChar32 c = icu_at(*source, (INT)(limit - *source), 0, &next);
		const INT count = encode_character(args->converter, c, bytes);
		if (!count) {
			*status = U_INVALID_CHAR_FOUND;
			return;
		}
		*source += next;
		put_bytes(args, bytes, count, offset, status);
	}
}

/* Characters that show nothing, whose loss a reader does not notice. */
static BOOL is_ignorable(UChar32 c)
{
	static const UChar32 ranges[][2] = {{0xad, 0xad}, {0x34f, 0x34f}, {0x61c, 0x61c}, {0x115f, 0x1160}, {0x17b4, 0x17b5}, {0x180b, 0x180f},
		{0x200b, 0x200f}, {0x202a, 0x202e}, {0x2060, 0x206f}, {0x3164, 0x3164}, {0xfe00, 0xfe0f}, {0xfeff, 0xfeff}, {0xffa0, 0xffa0},
		{0xfff0, 0xfff8}, {0x1bca0, 0x1bca3}, {0x1d173, 0x1d17a}, {0xe0000, 0xe0fff}};
	for (SIZE_T index = 0; index < ARRAYSIZE(ranges); ++index)
		if (c >= ranges[index][0] && c <= ranges[index][1])
			return TRUE;
	return FALSE;
}

/* A context of "i" leaves text that is wrong in itself, not only missing in the encoding, as an error. */
static BOOL may_replace(const void *context, converter_reason reason)
{
	return reason <= reason_irregular && (!context || (*(const char *)context == 'i' && reason == reason_unassigned));
}
