/* SPDX-License-Identifier: MIT */
#ifndef RAVEN_ICU_CONVERTER_H
#define RAVEN_ICU_CONVERTER_H
#include "internal.h"

/* Text converters by name, a piece of text at a time: the Unicode encodings here, the rest on the system's code pages. The argument
 * blocks and callbacks are the ones of ICU's public documentation, since programs bring their own callbacks. */

#define U_FILE_ACCESS_ERROR 4
#define U_TRUNCATED_CHAR_FOUND 11
#define U_ILLEGAL_CHAR_FOUND 12

typedef enum { reason_unassigned, reason_illegal, reason_irregular, reason_reset, reason_close, reason_clone } converter_reason;

typedef struct UConverter UConverter;

typedef struct {
	WORD size;
	UBool flush;
	UConverter *converter;
	const char *source, *source_limit;
	UChar *target;
	const UChar *target_limit;
	INT *offsets;
} to_unicode_args;

typedef struct {
	WORD size;
	UBool flush;
	UConverter *converter;
	const UChar *source, *source_limit;
	char *target;
	const char *target_limit;
	INT *offsets;
} from_unicode_args;

typedef void (__cdecl *to_unicode_callback)(const void *context, to_unicode_args *args, const char *bytes, INT length, converter_reason reason,
	UErrorCode *status);
typedef void (__cdecl *from_unicode_callback)(const void *context, from_unicode_args *args, const UChar *units, INT length, UChar32 c,
	converter_reason reason, UErrorCode *status);

/* The encodings no code page stands for: how wide a unit is, and which of its bytes comes first when the text does not say. */
typedef enum { form_page, form_utf8, form_utf16, form_utf32 } encoding_form;
typedef enum { order_little, order_big, order_marked } byte_order;

typedef struct {
	const char *name;
	UINT page;
	encoding_form form;
	byte_order order;
	/* Other names, each ended by a zero, with an empty one at the end. The first is the one of MIME or IANA when it differs. */
	const char *aliases;
} encoding;

struct UConverter {
	const encoding *kind;
	INT widest;
	byte_order read_order;
	BOOL mark_written;
	BYTE leads[12];
	/* The upper half of a single-byte page, once the first text has asked for it; 0xffff has no character. */
	UChar *table;
	/* The start of a character whose rest has not come yet. */
	BYTE bytes[8];
	INT count;
	UChar high;
	/* What did not fit the caller's buffer. */
	UChar units_left[64];
	char bytes_left[128];
	INT units_left_count, bytes_left_count;
	char substitute[8];
	INT substitute_length;
	char wrong_bytes[8];
	UChar wrong_units[2];
	INT wrong_byte_count, wrong_unit_count;
	to_unicode_callback to_callback;
	from_unicode_callback from_callback;
	const void *to_context, *from_context;
};

const encoding *encoding_named(const char *name);
/* The bytes of a character, at most 8; 0 when the encoding has none for it. */
INT encode_character(UConverter *converter, UChar32 c, char *bytes);
/* The bytes taken by the character at the start of `bytes`: 0 when it needs more, below zero when so many make none. A mark of the
 * byte order gives U_SENTINEL. */
INT decode_character(UConverter *converter, const BYTE *bytes, INT count, UChar32 *c, converter_reason *reason);

#define ICU(type) type __cdecl
ICU(void) UCNV_TO_U_CALLBACK_SUBSTITUTE(const void *context, to_unicode_args *args, const char *bytes, INT length, converter_reason reason, UErrorCode *status);
ICU(void) UCNV_FROM_U_CALLBACK_SUBSTITUTE(const void *context, from_unicode_args *args, const UChar *units, INT length, UChar32 c, converter_reason reason, UErrorCode *status);
ICU(UConverter *) ucnv_open(const char *name, UErrorCode *status);
ICU(void) ucnv_close(UConverter *converter);
ICU(void) ucnv_reset(UConverter *converter);
ICU(void) ucnv_resetToUnicode(UConverter *converter);
ICU(void) ucnv_resetFromUnicode(UConverter *converter);
ICU(void) ucnv_toUnicode(UConverter *converter, UChar **target, const UChar *target_limit, const char **source, const char *source_limit, INT *offsets, UBool flush, UErrorCode *status);
ICU(void) ucnv_fromUnicode(UConverter *converter, char **target, const char *target_limit, const UChar **source, const UChar *source_limit, INT *offsets, UBool flush, UErrorCode *status);
#endif
