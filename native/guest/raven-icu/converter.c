/* SPDX-License-Identifier: MIT */
#include "converter.h"

/* Converters that take text a buffer at a time: what a buffer cuts in two waits in the converter for the next one, and so does what
 * did not fit the output. */

ICU(UConverter *) ucnv_open(const char *name, UErrorCode *status)
{
	if (U_FAILED(*status))
		return NULL;
	const encoding *kind = encoding_named(name);
	UConverter *converter = kind ? icu_alloc(sizeof *converter) : NULL;
	if (!converter) {
		*status = kind ? U_MEMORY_ALLOCATION_ERROR : U_FILE_ACCESS_ERROR;
		return NULL;
	}
	converter->kind = kind;
	converter->to_callback = UCNV_TO_U_CALLBACK_SUBSTITUTE;
	converter->from_callback = UCNV_FROM_U_CALLBACK_SUBSTITUTE;
	converter->widest = kind->form == form_utf8 ? 3 : kind->form == form_utf16 ? 2 : 4;
	if (kind->form == form_page) {
		CPINFO about;
		converter->widest = 1;
		if (GetCPInfo(kind->page, &about)) {
			converter->widest = (INT)about.MaxCharSize;
			CopyMemory(converter->leads, about.LeadByte, sizeof about.LeadByte < sizeof converter->leads ? sizeof about.LeadByte : sizeof converter->leads);
		}
		converter->substitute[0] = kind->page == 20127 || kind->page == 28591 ? 0x1a : '?';
		converter->substitute_length = 1;
	} else {
		converter->substitute_length = encode_character(converter, 0xfffd, converter->substitute);
	}
	ucnv_reset(converter);
	return converter;
}

ICU(UConverter *) ucnv_openU(const UChar *name, UErrorCode *status)
{
	char narrow[64];
	INT length = 0;
	if (U_FAILED(*status))
		return NULL;
	if (!name)
		return ucnv_open(NULL, status);
	for (; name[length]; ++length) {
		if (length == (INT)sizeof narrow - 1 || name[length] > 0x7f) {
			*status = U_ILLEGAL_ARGUMENT_ERROR;
			return NULL;
		}
		narrow[length] = (char)name[length];
	}
	narrow[length] = 0;
	return ucnv_open(narrow, status);
}

ICU(void) ucnv_resetToUnicode(UConverter *converter)
{
	if (!converter)
		return;
	converter->read_order = converter->kind->order;
	converter->count = converter->units_left_count = converter->wrong_byte_count = 0;
}

ICU(void) ucnv_resetFromUnicode(UConverter *converter)
{
	if (!converter)
		return;
	converter->high = 0;
	converter->mark_written = FALSE;
	converter->bytes_left_count = converter->wrong_unit_count = 0;
}

ICU(void) ucnv_reset(UConverter *converter)
{
	ucnv_resetToUnicode(converter);
	ucnv_resetFromUnicode(converter);
}

ICU(void) ucnv_close(UConverter *converter)
{
	if (!converter)
		return;
	icu_free(converter->table);
	icu_free(converter);
}

/* A copy with its own state. The caller's memory is never big enough to be used, which callers have to expect. */
ICU(UConverter *) ucnv_safeClone(const UConverter *converter, void *memory, INT *size, UErrorCode *status)
{
	(void)memory;
	if (U_FAILED(*status))
		return NULL;
	if (!converter) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return NULL;
	}
	if (size && !*size) {
		*size = 1;
		return NULL;
	}
	UConverter *copy = icu_alloc(sizeof *copy);
	if (!copy) {
		*status = U_MEMORY_ALLOCATION_ERROR;
		return NULL;
	}
	*copy = *converter;
	copy->table = NULL;
	return copy;
}

ICU(UConverter *) ucnv_clone(const UConverter *converter, UErrorCode *status) { return ucnv_safeClone(converter, NULL, NULL, status); }

ICU(const char *) ucnv_getName(const UConverter *converter, UErrorCode *status)
{
	if (U_FAILED(*status))
		return NULL;
	if (converter)
		return converter->kind->name;
	*status = U_ILLEGAL_ARGUMENT_ERROR;
	return NULL;
}

ICU(signed char) ucnv_getMaxCharSize(const UConverter *converter) { return (signed char)converter->widest; }

ICU(signed char) ucnv_getMinCharSize(const UConverter *converter)
{
	return converter->kind->form == form_utf16 ? 2 : converter->kind->form == form_utf32 ? 4 : 1;
}

ICU(INT) ucnv_getCCSID(const UConverter *converter, UErrorCode *status)
{
	return U_FAILED(*status) ? -1 : (INT)converter->kind->page;
}

ICU(void) ucnv_getSubstChars(const UConverter *converter, char *bytes, signed char *length, UErrorCode *status)
{
	if (U_FAILED(*status))
		return;
	if (*length < converter->substitute_length) {
		*status = U_INDEX_OUTOFBOUNDS_ERROR;
		return;
	}
	CopyMemory(bytes, converter->substitute, converter->substitute_length);
	*length = (signed char)converter->substitute_length;
}

ICU(void) ucnv_setSubstChars(UConverter *converter, const char *bytes, signed char length, UErrorCode *status)
{
	if (U_FAILED(*status))
		return;
	if (length < 0 || length > (INT)sizeof converter->substitute) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return;
	}
	CopyMemory(converter->substitute, bytes, length);
	converter->substitute_length = length;
}

ICU(void) ucnv_getInvalidChars(const UConverter *converter, char *bytes, signed char *length, UErrorCode *status)
{
	if (U_FAILED(*status))
		return;
	if (*length < converter->wrong_byte_count) {
		*status = U_INDEX_OUTOFBOUNDS_ERROR;
		return;
	}
	CopyMemory(bytes, converter->wrong_bytes, converter->wrong_byte_count);
	*length = (signed char)converter->wrong_byte_count;
}

ICU(void) ucnv_getInvalidUChars(const UConverter *converter, UChar *units, signed char *length, UErrorCode *status)
{
	if (U_FAILED(*status))
		return;
	if (*length < converter->wrong_unit_count) {
		*status = U_INDEX_OUTOFBOUNDS_ERROR;
		return;
	}
	CopyMemory(units, converter->wrong_units, converter->wrong_unit_count * sizeof *units);
	*length = (signed char)converter->wrong_unit_count;
}

ICU(void) ucnv_getToUCallBack(const UConverter *converter, to_unicode_callback *callback, const void **context)
{
	*callback = converter->to_callback;
	*context = converter->to_context;
}

ICU(void) ucnv_getFromUCallBack(const UConverter *converter, from_unicode_callback *callback, const void **context)
{
	*callback = converter->from_callback;
	*context = converter->from_context;
}

ICU(void) ucnv_setToUCallBack(UConverter *converter, to_unicode_callback callback, const void *context, to_unicode_callback *old,
	const void **old_context, UErrorCode *status)
{
	if (U_FAILED(*status))
		return;
	if (old)
		*old = converter->to_callback;
	if (old_context)
		*old_context = converter->to_context;
	converter->to_callback = callback;
	converter->to_context = context;
}

ICU(void) ucnv_setFromUCallBack(UConverter *converter, from_unicode_callback callback, const void *context, from_unicode_callback *old,
	const void **old_context, UErrorCode *status)
{
	if (U_FAILED(*status))
		return;
	if (old)
		*old = converter->from_callback;
	if (old_context)
		*old_context = converter->from_context;
	converter->from_callback = callback;
	converter->from_context = context;
}

/* How much of the text taken so far waits for the rest of its character. */
ICU(INT) ucnv_toUCountPending(const UConverter *converter, UErrorCode *status) { return U_FAILED(*status) ? -1 : converter->count; }

ICU(INT) ucnv_fromUCountPending(const UConverter *converter, UErrorCode *status) { return U_FAILED(*status) ? -1 : converter->high != 0; }

ICU(INT) ucnv_toUChars(UConverter *converter, UChar *target, INT capacity, const char *source, INT length, UErrorCode *status)
{
	UChar scratch[256], *at = target;
	if (U_FAILED(*status))
		return 0;
	if (!converter || capacity < 0 || (capacity && !target) || length < -1 || (length && !source)) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return 0;
	}
	const char *end = source + (length < 0 ? lstrlenA(source) : length);
	ucnv_resetToUnicode(converter);
	ucnv_toUnicode(converter, &at, target + capacity, &source, end, NULL, TRUE, status);
	INT total = (INT)(at - target);
	/* The length is wanted even when the text does not fit. */
	while (*status == U_BUFFER_OVERFLOW_ERROR) {
		*status = U_ZERO_ERROR;
		at = scratch;
		ucnv_toUnicode(converter, &at, scratch + ARRAYSIZE(scratch), &source, end, NULL, TRUE, status);
		total += (INT)(at - scratch);
	}
	if (total < capacity)
		target[total] = 0;
	return icu_finish(total, capacity, status);
}

ICU(INT) ucnv_fromUChars(UConverter *converter, char *target, INT capacity, const UChar *source, INT length, UErrorCode *status)
{
	char scratch[512], *at = target;
	if (U_FAILED(*status))
		return 0;
	if (!converter || capacity < 0 || (capacity && !target) || length < -1 || (length && !source)) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return 0;
	}
	const UChar *end = source + icu_length(source, length);
	ucnv_resetFromUnicode(converter);
	ucnv_fromUnicode(converter, &at, target + capacity, &source, end, NULL, TRUE, status);
	INT total = (INT)(at - target);
	while (*status == U_BUFFER_OVERFLOW_ERROR) {
		*status = U_ZERO_ERROR;
		at = scratch;
		ucnv_fromUnicode(converter, &at, scratch + sizeof scratch, &source, end, NULL, TRUE, status);
		total += (INT)(at - scratch);
	}
	if (total < capacity)
		target[total] = 0;
	return icu_finish(total, capacity, status);
}

/* From one encoding to another by name; no name means the system's. */
ICU(INT) ucnv_convert(const char *to_name, const char *from_name, char *target, INT capacity, const char *source, INT length, UErrorCode *status)
{
	INT bytes = 0;
	if (U_FAILED(*status))
		return 0;
	if (!source || capacity < 0 || (capacity && !target) || length < -1) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return 0;
	}
	UConverter *from = ucnv_open(from_name, status), *to = ucnv_open(to_name, status);
	if (!U_FAILED(*status)) {
		if (length < 0 && from->kind->form == form_utf16)
			length = icu_length((const UChar *)source, -1) * (INT)sizeof(UChar);
		else if (length < 0)
			length = lstrlenA(source);
		/* No character has more code units than bytes, save where a few bytes stand for an unknown one. */
		const INT room = length + 1;
		UChar *wide = icu_alloc(room * sizeof *wide);
		if (wide) {
			const INT units = ucnv_toUChars(from, wide, room, source, length, status);
			bytes = ucnv_fromUChars(to, target, capacity, wide, units, status);
			icu_free(wide);
		} else {
			*status = U_MEMORY_ALLOCATION_ERROR;
		}
	}
	ucnv_close(from);
	ucnv_close(to);
	return bytes;
}
