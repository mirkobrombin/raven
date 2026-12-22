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

ICU(void) UCNV_TO_U_CALLBACK_SUBSTITUTE(const void *context, to_unicode_args *args, const char *bytes, INT length, converter_reason reason, UErrorCode *status)
{
	(void)bytes;
	(void)length;
	if (!may_replace(context, reason))
		return;
	*status = U_ZERO_ERROR;
	ucnv_cbToUWriteSub(args, 0, status);
}

ICU(void) UCNV_FROM_U_CALLBACK_SUBSTITUTE(const void *context, from_unicode_args *args, const UChar *units, INT length, UChar32 c, converter_reason reason, UErrorCode *status)
{
	(void)units;
	(void)length;
	if (!may_replace(context, reason) && !(reason == reason_unassigned && is_ignorable(c)))
		return;
	*status = U_ZERO_ERROR;
	if (reason != reason_unassigned || !is_ignorable(c))
		ucnv_cbFromUWriteSub(args, 0, status);
}

ICU(void) UCNV_TO_U_CALLBACK_SKIP(const void *context, to_unicode_args *args, const char *bytes, INT length, converter_reason reason, UErrorCode *status)
{
	(void)args;
	(void)bytes;
	(void)length;
	if (may_replace(context, reason))
		*status = U_ZERO_ERROR;
}

ICU(void) UCNV_FROM_U_CALLBACK_SKIP(const void *context, from_unicode_args *args, const UChar *units, INT length, UChar32 c, converter_reason reason, UErrorCode *status)
{
	(void)args;
	(void)units;
	(void)length;
	if (may_replace(context, reason) || (reason == reason_unassigned && is_ignorable(c)))
		*status = U_ZERO_ERROR;
}

/* The error stays, and with it the conversion ends there. */
ICU(void) UCNV_TO_U_CALLBACK_STOP(const void *context, to_unicode_args *args, const char *bytes, INT length, converter_reason reason, UErrorCode *status)
{
	(void)context;
	(void)args;
	(void)bytes;
	(void)length;
	(void)reason;
	(void)status;
}

ICU(void) UCNV_FROM_U_CALLBACK_STOP(const void *context, from_unicode_args *args, const UChar *units, INT length, UChar32 c, converter_reason reason, UErrorCode *status)
{
	(void)context;
	(void)args;
	(void)units;
	(void)length;
	if (reason == reason_unassigned && is_ignorable(c))
		*status = U_ZERO_ERROR;
}

/* Takes the bytes in the converter that make no character out of it and asks the callback about them. */
static void report_bytes(to_unicode_args *args, INT length, INT offset, converter_reason reason, UErrorCode *status)
{
	UConverter *converter = args->converter;
	CopyMemory(converter->wrong_bytes, converter->bytes, length);
	converter->wrong_byte_count = length;
	converter->count -= length;
	MoveMemory(converter->bytes, converter->bytes + length, converter->count);
	INT *const offsets = args->offsets;
	converter->to_callback(converter->to_context, args, converter->wrong_bytes, length, reason, status);
	/* What a callback writes counts from the character it was asked about. */
	for (INT *at = offsets; at && at < args->offsets; ++at)
		*at = offset < 0 ? -1 : *at + offset;
}

ICU(void) ucnv_toUnicode(UConverter *converter, UChar **target, const UChar *target_limit, const char **source, const char *source_limit, INT *offsets, UBool flush, UErrorCode *status)
{
	if (!status || U_FAILED(*status))
		return;
	if (!converter || !target || !source || *target > target_limit || *source > source_limit) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return;
	}
	to_unicode_args args = {sizeof args, flush, converter, *source, source_limit, *target, target_limit, offsets};
	const char *const start = *source;
	const INT waiting = converter->units_left_count;
	converter->units_left_count = 0;
	if (waiting) {
		UChar units[ARRAYSIZE(converter->units_left)];
		CopyMemory(units, converter->units_left, waiting * sizeof *units);
		put_units(&args, units, waiting, -1, status);
	}
	while (!U_FAILED(*status)) {
		UChar32 c = 0;
		converter_reason reason = reason_illegal;
		INT used = converter->count ? decode_character(converter, converter->bytes, converter->count, &c, &reason) : 0;
		if (!used && args.source < args.source_limit) {
			if (args.target == args.target_limit) {
				*status = U_BUFFER_OVERFLOW_ERROR;
				break;
			}
			converter->bytes[converter->count++] = (BYTE)*args.source++;
			continue;
		}
		const INT offset = (INT)(args.source - start) - converter->count;
		if (!used) {
			if (!flush || !converter->count)
				break;
			*status = U_TRUNCATED_CHAR_FOUND;
			report_bytes(&args, converter->count, offset < 0 ? -1 : offset, reason_illegal, status);
		} else if (used < 0) {
			*status = reason == reason_unassigned ? U_INVALID_CHAR_FOUND : U_ILLEGAL_CHAR_FOUND;
			report_bytes(&args, -used, offset < 0 ? -1 : offset, reason, status);
		} else {
			converter->count -= used;
			MoveMemory(converter->bytes, converter->bytes + used, converter->count);
			if (c == U_SENTINEL)
				continue;
			const UChar units[2] = {(UChar)(c < 0x10000 ? c : 0xd800 + ((c - 0x10000) >> 10)), (UChar)(0xdc00 + ((c - 0x10000) & 0x3ff))};
			put_units(&args, units, c < 0x10000 ? 1 : 2, offset < 0 ? -1 : offset, status);
		}
	}
	*source = args.source;
	*target = args.target;
	/* The end of a text leaves the converter ready for another. */
	if (flush && !U_FAILED(*status))
		ucnv_resetToUnicode(converter);
}

static void report_units(from_unicode_args *args, UChar32 c, INT offset, converter_reason reason, UErrorCode *status)
{
	UConverter *converter = args->converter;
	INT *const offsets = args->offsets;
	converter->wrong_unit_count = c < 0x10000 ? 1 : 2;
	converter->wrong_units[0] = (UChar)(c < 0x10000 ? c : 0xd800 + ((c - 0x10000) >> 10));
	converter->wrong_units[1] = (UChar)(0xdc00 + ((c - 0x10000) & 0x3ff));
	converter->from_callback(converter->from_context, args, converter->wrong_units, converter->wrong_unit_count, c, reason, status);
	for (INT *at = offsets; at && at < args->offsets; ++at)
		*at = offset < 0 ? -1 : *at + offset;
}

ICU(void) ucnv_fromUnicode(UConverter *converter, char **target, const char *target_limit, const UChar **source, const UChar *source_limit, INT *offsets, UBool flush, UErrorCode *status)
{
	char bytes[8];
	if (!status || U_FAILED(*status))
		return;
	if (!converter || !target || !source || *target > target_limit || *source > source_limit) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return;
	}
	from_unicode_args args = {sizeof args, flush, converter, *source, source_limit, *target, target_limit, offsets};
	const UChar *const start = *source;
	const INT waiting = converter->bytes_left_count;
	converter->bytes_left_count = 0;
	if (waiting) {
		char left[sizeof converter->bytes_left];
		CopyMemory(left, converter->bytes_left, waiting);
		put_bytes(&args, left, waiting, -1, status);
	}
	while (!U_FAILED(*status)) {
		const BOOL more = args.source < args.source_limit;
		if (!more && (!flush || !converter->high))
			break;
		if (args.target == args.target_limit) {
			*status = U_BUFFER_OVERFLOW_ERROR;
			break;
		}
		/* Text in units wider than a byte starts with a mark of their order when its name does not tell it. */
		if (converter->kind->order == order_marked && !converter->mark_written) {
			converter->mark_written = TRUE;
			put_bytes(&args, bytes, encode_character(converter, 0xfeff, bytes), -1, status);
			continue;
		}
		UChar32 c = converter->high;
		const INT offset = (INT)(args.source - start) - (c ? 1 : 0);
		converter->high = 0;
		if (!more) {
			*status = U_TRUNCATED_CHAR_FOUND;
			report_units(&args, c, offset, reason_illegal, status);
			continue;
		}
		if (!c) {
			c = *args.source++;
			if (c >= 0xd800 && c < 0xdc00) {
				converter->high = (UChar)c;
				continue;
			}
		} else if (*args.source >= 0xdc00 && *args.source < 0xe000) {
			c = 0x10000 + ((c - 0xd800) << 10) + (*args.source++ - 0xdc00);
		}
		if (c >= 0xd800 && c < 0xe000) {
			*status = U_ILLEGAL_CHAR_FOUND;
			report_units(&args, c, offset, reason_illegal, status);
			continue;
		}
		const INT count = encode_character(converter, c, bytes);
		if (count) {
			put_bytes(&args, bytes, count, offset, status);
		} else {
			*status = U_INVALID_CHAR_FOUND;
			report_units(&args, c, offset, reason_unassigned, status);
		}
	}
	*source = args.source;
	*target = args.target;
	if (flush && !U_FAILED(*status))
		ucnv_resetFromUnicode(converter);
}
