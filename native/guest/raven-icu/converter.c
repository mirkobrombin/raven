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
