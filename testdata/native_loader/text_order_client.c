/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The order of texts: of the characters of several scripts, of words in several languages, under each flag, and the keys that sort alike. */
#include <windows.h>
#ifndef SHOW_LINES
#include "text_order_answers.inc"
#endif
#include "measured_lines.h"

typedef struct { WCHAR text[24]; } word;
static word words[700];

static int order(const WCHAR *locale, DWORD flags, const word *one, const word *other)
{
	return CompareStringEx(locale, flags, one->text, -1, other->text, -1, NULL, NULL, 0) - 2;
}

static void sort(const WCHAR *locale, DWORD flags, int count)
{
	for (int at = 1; at < count; ++at) {
		const word moved = words[at];
		int low = 0, high = at;
		while (low < high) {
			const int middle = (low + high) / 2;
			if (order(locale, flags, &moved, &words[middle]) < 0)
				high = middle;
			else
				low = middle + 1;
		}
		MoveMemory(&words[low + 1], &words[low], (at - low) * sizeof *words);
		words[low] = moved;
	}
}

static void show(const WCHAR *locale, DWORD flags, int count, int per_line)
{
	for (int at = 0; at < count; ++at) {
		if (at)
			note(order(locale, flags, &words[at - 1], &words[at]) ? " " : "=");
		for (const WCHAR *unit = words[at].text; *unit; ++unit)
			if (*unit > ' ' && *unit < 127 && words[at].text[1])
				note("%c", *unit);
			else
				note("<%x>", *unit);
		if (at % per_line == per_line - 1)
			note("\n");
	}
	note("\n");
}

/* Whether the keys of neighbours order as the texts do. */
static void keys(const WCHAR *locale, DWORD flags, int count)
{
	static BYTE one[400], other[400];
	int apart = 0;
	for (int at = 1; at < count; ++at) {
		const int first = LCMapStringEx(locale, LCMAP_SORTKEY | flags, words[at - 1].text, -1, (WCHAR *)one, sizeof one, NULL, NULL, 0);
		const int second = LCMapStringEx(locale, LCMAP_SORTKEY | flags, words[at].text, -1, (WCHAR *)other, sizeof other, NULL, NULL, 0);
		int bytes = 0;
		for (int index = 0; index < first && index < second && !bytes; ++index)
			bytes = (int)one[index] - (int)other[index];
		const int wanted = order(locale, flags, &words[at - 1], &words[at]);
		apart += (bytes > 0) - (bytes < 0) != wanted;
	}
	note("keys apart %d\n", apart);
}

static void characters(const char *name, DWORD flags, const WCHAR *ranges, int per_line)
{
	int count = 0;
	for (; *ranges; ranges += 2)
		for (UINT unit = ranges[0]; unit <= ranges[1] && count < ARRAYSIZE(words); ++unit) {
			ZeroMemory(&words[count], sizeof *words);
			words[count++].text[0] = (WCHAR)unit;
		}
	note("%s %d\n", name, count);
	sort(L"en-US", flags, count);
	show(L"en-US", flags, count, per_line);
	keys(L"en-US", flags, count);
}

static void these(const char *name, const WCHAR *locale, DWORD flags, const WCHAR *const *texts, int count)
{
	ZeroMemory(words, sizeof words);
	for (int at = 0; at < count; ++at)
		lstrcpynW(words[at].text, texts[at], ARRAYSIZE(words[at].text));
	note("%s: ", name);
	sort(locale, flags, count);
	show(locale, flags, count, 1000);
	keys(locale, flags, count);
}

void raven_entry(void)
{
	static const WCHAR *const western[] = {L"zebra", L"Zebra", L"\xe4pfel", L"apfel", L"Apfel", L"\xc4pfel", L"aepfel", L"azur", L"\xe5ngstr\xf6m", L"cote", L"c\xf4te", L"cot\xe9",
		L"c\xf4t\xe9", L"Cote", L"co-op", L"coop", L"co op", L"Coop", L"CO-OP", L"stra\xdf" L"e", L"strasse", L"Strasse", L"\xf1u", L"nz", L"nu", L"\xf8l", L"ol", L"oz", L"\xe6on", L"aeon", L"af",
		L"\xfe" L"or", L"thor", L"\xf0" L"a", L"da", L"dz", L"\x142oda", L"loda", L"lz", L"\x131l", L"il", L"iz", L"we're", L"were", L"we", L"file10", L"file2", L"file 2", L"file_2", L"file-2", L"",
		L"a", L"A", L"a a", L"a-a", L"aa", L"a'a", L"\x65\x301t", L"\xe9t", L"et", L"\x24d0x", L"\xff41x", L"\xfb01x", L"fix", L"\x153u", L"oeu"};
	static const WCHAR *const regional[] = {L"a", L"\xe4", L"\xe5", L"\xe6", L"\xe0", L"\x105", L"b", L"c", L"\xe7", L"\x10d", L"\x107", L"ch", L"cz", L"d", L"\x111", L"dz", L"d\x17e", L"e", L"\xe9", L"\x119",
		L"g", L"\x11f", L"gz", L"h", L"hz", L"i", L"\x131", L"\xed", L"j", L"l", L"\x142", L"ll", L"lz", L"lj", L"m", L"n", L"\xf1", L"\x144", L"nz", L"nj", L"o", L"\xf6", L"\xf8", L"\xf5", L"\xf3", L"\x151", L"oz", L"p",
		L"r", L"\x159", L"rz", L"s", L"\x161", L"\x15b", L"\x15f", L"sz", L"t", L"\xfe", L"th", L"tz", L"u", L"\xfc", L"\x171", L"uz", L"v", L"w", L"x", L"y", L"\xfd", L"z", L"\x17e", L"\x17a", L"\x17c", L"zz", L"ae", L"az", L"oe", L"ue", L"y", L"yz"};
	static const WCHAR *const eastern[] = {L"\x3042", L"\x30a2", L"\xff71", L"\x3041", L"\x3044", L"\x30a4", L"\x304b", L"\x304c", L"\x30ab", L"\x30ac", L"\xff76", L"\xff76\xff9e", L"\x3042\x3042", L"\x3042\x30fc", L"\x30a2\x30fc", L"\x30a2\x30a2",
		L"\x3093", L"\x4e00", L"\x4e8c", L"\x4e9c", L"\x65e5", L"\x672c", L"\xac00", L"\xac01", L"\xb098", L"\x5b57", L"\x3105", L"z", L"1", L"\xff11", L"\xff21", L"A"};
	static const WCHAR *const locales[] = {L"en-US", L"", L"de-DE", L"de-DE_phoneb", L"sv-SE", L"fi-FI", L"da-DK", L"nb-NO", L"es-ES", L"es-ES_tradnl", L"tr-TR", L"pl-PL", L"cs-CZ", L"sk-SK", L"hu-HU", L"hr-HR",
		L"ro-RO", L"lt-LT", L"lv-LV", L"et-EE", L"is-IS", L"fr-FR", L"fr-CA", L"vi-VN", L"az-Latn-AZ", L"cy-GB", L"sq-AL"};
	static const DWORD flags[] = {0, SORT_STRINGSORT, NORM_IGNORECASE, NORM_IGNORENONSPACE, NORM_IGNORECASE | NORM_IGNORENONSPACE, NORM_IGNORESYMBOLS, NORM_IGNOREWIDTH, NORM_IGNOREKANATYPE,
		LINGUISTIC_IGNORECASE, LINGUISTIC_IGNOREDIACRITIC, SORT_DIGITSASNUMBERS, NORM_LINGUISTIC_CASING};
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	characters("ascii", 0, L"\x1\x7f", 32);
	characters("ascii as strings", SORT_STRINGSORT, L"\x1\x7f", 32);
	characters("latin", 0, L"AZaz\xa0\x17f", 32);
	characters("more latin", 0, L"az\x180\x24f\x1e00\x1eff", 32);
	characters("greek and cyrillic", 0, L"zz\x370\x3ff\x400\x45f\x490\x4ff", 32);
	characters("hebrew and arabic", 0, L"zz\x5b0\x5f4\x60c\x6ff", 32);
	characters("other scripts", 0, L"zz\x531\x587\x905\x939\xe01\xe3a\x10d0\x10ff", 32);
	characters("signs", 0, L"09az\x2000\x206f\x20a0\x20bf\x2100\x218f", 32);
	characters("more signs", 0, L"09az\x2190\x2211\x2460\x24ff\x2500\x2510\x25a0\x25b0\x2600\x2610", 32);
	characters("japanese", 0, L"09az\x3001\x3020\x3041\x3096\x3099\x30ff\xff01\xff9f", 32);
	for (int at = 0; at < ARRAYSIZE(locales); ++at) {
		char name[40];
		wsprintfA(name, "words of %ls", locales[at]);
		these(name, locales[at], 0, regional, ARRAYSIZE(regional));
	}
	for (int at = 0; at < ARRAYSIZE(flags); ++at) {
		char name[40];
		wsprintfA(name, "words with %lx", flags[at]);
		these(name, L"en-US", flags[at], western, ARRAYSIZE(western));
		wsprintfA(name, "eastern with %lx", flags[at]);
		these(name, L"en-US", flags[at], eastern, ARRAYSIZE(eastern));
	}
	these("eastern of Japan", L"ja-JP", 0, eastern, ARRAYSIZE(eastern));
	these("eastern of China", L"zh-CN", 0, eastern, ARRAYSIZE(eastern));
	these("eastern of Korea", L"ko-KR", 0, eastern, ARRAYSIZE(eastern));
	measured_end();
}
