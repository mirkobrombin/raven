/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* bcp47mrm.dll: the language tag checks of the resource loader. IsWellFormedTag tells whether a tag follows the syntax of BCP 47
 * (RFC 5646, section 2.1): a language with its extended languages, a script, a region, variants, extensions and a private use part
 * in that order, a private use tag alone, or one of the grandfathered tags. Whether the subtags are registered is not asked. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static BOOL letter(WCHAR c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static BOOL digit(WCHAR c) { return c >= '0' && c <= '9'; }

/* The subtags of a tag, split at its hyphens; an empty one makes the tag malformed. */
struct subtag {
	const WCHAR *text;
	UINT length;
};

static BOOL all(const struct subtag *part, BOOL (*kind)(WCHAR))
{
	for (UINT index = 0; index < part->length; index++)
		if (!kind(part->text[index]))
			return FALSE;
	return TRUE;
}

static BOOL alphanumeric(WCHAR c) { return letter(c) || digit(c); }

static BOOL same(const WCHAR *tag, const char *text)
{
	for (; *tag && *text; tag++, text++)
		if ((*tag | 0x20) != (*text | 0x20))
			return FALSE;
	return !*tag && !*text;
}

/* The tags RFC 5646 keeps from before its syntax: the irregular ones, which do not follow it, and the regular ones, which follow it
 * only in form. */
static const char *const grandfathered[] = {"en-GB-oed", "i-ami", "i-bnn", "i-default", "i-enochian", "i-hak", "i-klingon", "i-lux",
	"i-mingo", "i-navajo", "i-pwn", "i-tao", "i-tay", "i-tsu", "sgn-BE-FR", "sgn-BE-NL", "sgn-CH-DE", "art-lojban", "cel-gaulish",
	"no-bok", "no-nyn", "zh-guoyu", "zh-hakka", "zh-min", "zh-min-nan", "zh-xiang"};
