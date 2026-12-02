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

static BOOL singleton(const struct subtag *part, WCHAR which) { return part->length == 1 && (part->text[0] | 0x20) == which; }

/* A private use part from `at`: "x" and one or more subtags of one to eight characters. */
static UINT private_use(const struct subtag *parts, UINT count, UINT at)
{
	if (at >= count || !singleton(&parts[at], 'x') || at + 1 >= count)
		return 0;
	return count - at;
}

static UINT language_tag(const struct subtag *parts, UINT count)
{
	UINT at = 0;
	// The language: two or three letters with up to three extended languages, four letters (reserved), or five to eight letters.
	if (!all(&parts[0], letter) || parts[0].length < 2)
		return 0;
	at++;
	if (parts[0].length <= 3)
		for (UINT extended = 0; extended < 3 && at < count && parts[at].length == 3 && all(&parts[at], letter); extended++)
			at++;
	if (at < count && parts[at].length == 4 && all(&parts[at], letter))
		at++;
	if (at < count && ((parts[at].length == 2 && all(&parts[at], letter)) || (parts[at].length == 3 && all(&parts[at], digit))))
		at++;
	while (at < count && ((parts[at].length >= 5) || (parts[at].length == 4 && digit(parts[at].text[0]))))
		at++;
	// Extensions: a singleton other than "x" and one or more subtags of two to eight characters.
	while (at < count && parts[at].length == 1 && !singleton(&parts[at], 'x')) {
		UINT next = at + 1;
		while (next < count && parts[next].length >= 2)
			next++;
		if (next == at + 1)
			return 0;
		at = next;
	}
	if (at < count) {
		const UINT rest = private_use(parts, count, at);
		if (!rest)
			return 0;
		at += rest;
	}
	return at;
}

__declspec(dllexport) BOOLEAN WINAPI IsWellFormedTag(const WCHAR *tag)
{
	struct subtag parts[64];
	UINT count = 0;
	if (!tag || !*tag)
		return FALSE;
	for (UINT index = 0; index < ARRAYSIZE(grandfathered); index++)
		if (same(tag, grandfathered[index]))
			return TRUE;
	for (const WCHAR *at = tag;;) {
		const WCHAR *end = at;
		while (*end && *end != '-')
			end++;
		if (end == at || end - at > 8 || count == ARRAYSIZE(parts))
			return FALSE;
		parts[count] = (struct subtag){at, (UINT)(end - at)};
		if (!all(&parts[count], alphanumeric))
			return FALSE;
		count++;
		if (!*end)
			break;
		at = end + 1;
	}
	if (singleton(&parts[0], 'x'))
		return private_use(parts, count, 0) == count;
	return language_tag(parts, count) == count;
}
