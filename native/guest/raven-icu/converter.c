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
