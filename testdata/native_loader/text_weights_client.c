/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The keys that texts are sorted by: of every character under each flag, of marks, long vowels, digits and old syllables in a text, and of what each
 * language orders in its own way. */
#include <windows.h>
#ifndef SHOW_LINES
#include "text_weights_answers.inc"
#endif
#include "measured_lines.h"

static BYTE made[600];

static int key(const WCHAR *locale, DWORD flags, const WCHAR *text, int count)
{
	return LCMapStringEx(locale, LCMAP_SORTKEY | flags, text, count, (WCHAR *)made, sizeof made, NULL, NULL, 0);
}

static void write_key(int size)
{
	static const char digits[] = "0123456789abcdef";
	char text[2 * sizeof made + 1];
	for (int at = 0; at < size; ++at) {
		text[2 * at] = digits[made[at] >> 4];
		text[2 * at + 1] = digits[made[at] & 15];
	}
	text[2 * size] = 0;
	note("%s", text);
}

static void show(const WCHAR *locale, DWORD flags, const WCHAR *text)
{
	for (const WCHAR *unit = text; *unit; ++unit)
		note("%x ", *unit);
	note("flags %x: ", flags);
	write_key(key(locale, flags, text, -1));
	note("\n");
}

/* Writes a text's key if the language has one of its own for it. */
static void own_key(const WCHAR *locale, const WCHAR *text, int count)
{
	static BYTE common[sizeof made];
	const int size = key(L"en-US", 0, text, count);
	CopyMemory(common, made, size);
	const int own = key(locale, 0, text, count);
	BOOL same = own == size;
	for (int at = 0; same && at < size; ++at)
		same = common[at] == made[at];
	if (same)
		return;
	for (int at = 0; at < count; ++at)
		note(at ? ",%x" : " %x", text[at]);
	note(":");
	write_key(own);
}

/* The characters that some language orders in its own way, alone and before each of those that may join them. */
static void language(const WCHAR *locale)
{
	static const WCHAR ranges[] = L"Az\xc0\x24f\x386\x3ce\x400\x51f\x5d0\x5ea\x610\x6d5\x700\x74f\x1200\x137f\x10d0\x10ff\x1e00\x1eff\x2d30\x2d6f\x3000\x30ff";
	static const WCHAR second[] = L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ\xb7\x17d\x17e\x179\x17a\x17b\x17c\x126\x127\x44c\x42c"
		L"\x300\x301\x302\x303\x304\x306\x307\x308\x309\x30a\x30b\x30c\x31b\x323\x326\x327\x328";
	note("language %ls\n", locale);
	for (const WCHAR *range = ranges; *range; range += 2) {
		note("%x:", range[0]);
		for (UINT unit = range[0] & ~15u; unit <= (range[1] | 15u); ++unit) {
			const WCHAR one = (WCHAR)unit;
			own_key(locale, &one, 1);
		}
		note("\n");
	}
	for (const WCHAR *range = ranges; range < ranges + 8; range += 2)
		for (UINT unit = range[0]; unit <= range[1]; ++unit) {
			if ((unit - range[0]) % 16 == 0)
				note("%x joined:", unit);
			for (const WCHAR *each = second; *each; ++each) {
				const WCHAR pair[] = {(WCHAR)unit, *each};
				own_key(locale, pair, 2);
			}
			if ((unit - range[0]) % 16 == 15 || unit == range[1])
				note("\n");
		}
}

/* Hungarian writes a doubled letter of two characters with its first one doubled. */
static void doubled(const WCHAR *locale)
{
	static const WCHAR *const letters[] = {L"ccs", L"ddz", L"ggy", L"lly", L"nny", L"ssz", L"tty", L"zzs", L"dzs", L"ddzs"};
	for (int each = 0; each < ARRAYSIZE(letters); ++each)
		for (int capitals = 0; capitals < 1 << lstrlenW(letters[each]); ++capitals) {
			WCHAR text[8];
			int size = 0;
			for (const WCHAR *unit = letters[each]; *unit; ++unit, ++size)
				text[size] = *unit & ~(capitals >> size & 1 ? 32 : 0);
			text[size] = 0;
			show(locale, 0, text);
		}
}

void raven_entry(void)
{
	static const WCHAR *const texts[] = {L"\x3041\x3042", L"\x3042\x3041", L"\x3042\x3042", L"\x3042\x3041\x3042", L"\x30a2\x3042", L"\x3042\x30a2", L"\x3042\x30a2\x3042",
		L"\x30a2\x3042\x30a2", L"\xff71\x3042", L"\x3042\xff71", L"\x3042\x30fc\x3042", L"\x3042\x3042\x30fc", L"\x3042\x30fc\x30fc",
		L"\x3041\x30fc", L"\x30a1\x30fc", L"\xff67\xff70", L"\xff71\xff70", L"\x3042\xff70", L"\x3042\x309d\x3042", L"\x3042\x309d\x30fc", L"\x3042\x30fc\x309d", L"\x3042\x30fd",
		L"\x30a2\x309d", L"\x3042\x309e", L"\x3042\x30fe", L"\x304c\x30fc", L"\x304c\x309e", L"a\x309d", L"\x309d", L"\x309e", L"\xff70", L"a\xff70",
		L"a\x3042", L"\x3042" L"a", L"a\x3041" L"a\x30a2", L"\x3042-\x30fc", L"\x3042 \x30fc", L"\x3042\x3099\x30fc", L"\x4e00\x30fc", L"\x4e00\x3005", L"\x3005", L"\x4e00\x3006",
		L"\x30f5", L"\x30f6", L"\x3095", L"\x3096", L"\x31f0", L"\x32d0", L"\x3300", L"\x3357", L"\x30f7", L"\x30f0\x3099", L"\xff66", L"\xff66\xff9e", L"\x3094", L"\x30f4",
		L"\xe9-", L"\xe6-", L"\x3042-", L"\x4e00-", L"\xd840\xdc00-", L"\x1100-", L"\xe000-", L"a\x301-", L"\x301-", L"\x378-", L"\x133-", L"\xfb03-", L"a-\x301", L"a\x1\x301", L" -",
		L"-\xad-", L"abcdefghijklmnopqrstuvwxyz-", L"-----", L"\xac00-", L"\x1100\x1161-", L"\x3041\x30fc-", L"\xe40\xe01-",
		L"a\x308\x308\x308\x308\x308\x308\x308\x308\x308\x308\x308\x308\x308\x308\x308\x308", L"a\x323\x323\x323\x323", L"a\x20dd", L"a\x32a", L"a\x378\x301", L"a\x200d\x301", L" \x301",
		L"1\x301", L"\x4e00\x301", L"\xac00\x301", L"\xd840\xdc00\x301", L"\xe6\x301", L"\x1fd", L"\xe000\x301", L"\x3042\x301", L"\x3042\x3099", L"\x3042\x309b", L"\x301\x301",
		L"\x301" L"A", L"A\x301", L"\x1ee4", L"\x5d0\x5b0", L"\x915\x93c", L"\x958", L"\xe40\xe40", L"\xe40" L"a", L"\xe40\xe48\xe01", L"\xe40\xe2f", L"\xec0\xe81", L"\xe40\xe81",
		L"\x1100\x1161\x11a8\x11a8", L"\x1100" L"a", L"\x1161\x11a8", L"\x11a8", L"\x1112\x1175\x11c2", L"\x1113\x1161", L"\x1100\x1160", L"\x115f\x1161", L"\xa960\x1161", L"\xd7b0",
		L"\xac00\x11a8\x11a8", L"\xac01\x11a8", L"\x1101", L"\x1102", L"\x1162", L"\x11a9", L"\x1109\x1161", L"\x119e",
		L"001a01", L"1a1", L"1\xff12", L"\xff11" L"2", L"\xff11\x0301", L"1\x0301" L"2", L"12345678901234567890", L"1234567", L"1.5", L"1-2", L"-1", L"\xbd" L"1", L"\x661\x662", L"0a",
		L"0\x660", L"1\xb2", L"\x2460" L"1", L"\x4e00" L"1", L"1\x966",
		L"\x100", L"\xa0", L"\x2002", L"\x3000", L"\xff0c", L"\xff70\xff70", L"\xe000\xe4", L"\xe000" L"a\x301", L"\x3041-\xff70", L"\x3042\x3005", L"\x4e00\x309d", L"\x4e00\x309e",
		L"\xac00\x30fc", L"\xac00\x3005", L"\x4e00\xff70", L"\xfa0e\x3005", L"\x9fff\x3005", L"\x4e00-\x3005",
		L"-\x30fc", L"$\x30fc", L"\x301\x30fc", L"\xe6\x30fc", L"\xe9\x30fc", L"A\x30fc", L"A\x3005", L"\xff21\x3005", L"\xb2\x3005", L"1\x30fc", L"\x30f5\x30fc", L"\x30f6\x30fc",
		L"\x30e3\x30fc", L"\x30c3\x30fc", L"\x30f3\x30fc", L"\x30f4\x30fc", L"\x30ef\x30fc", L"\x30f0\x30fc", L"\x30f1\x30fc", L"\x30f2\x30fc", L"\x30f7\x30fc", L"\x31f0\x30fc",
		L"\x32d0\x30fc", L"\x3300\x30fc",
		L"\x30ab\x30fc", L"\x30ad\x30fc", L"\x30af\x30fc", L"\x30b1\x30fc", L"\x30b3\x30fc", L"\x30c4\x30fc", L"\x30e4\x30fc", L"\x30e6\x30fc", L"\x30e8\x30fc", L"\x3042\x378\x30fc",
		L"\x3042\x301\x30fc", L"\x3042\x3031", L"\x3042\x3033\x3035", L"\x3042\x303b", L"\x3042\xa015", L"\x3042\x30a0", L"\x4e00\x303b", L"\x4e00\x3031",
		L"\xff70" L"a", L"\x3005\x3005", L"\x309d\x30fc", L"\x30fc\x301", L"\x3042\x30fc\x301", L"12345678901234567890123456789012345678901234567890", L"000000000000000000001", L"12-",
		L"123-", L"1\x378" L"2", L"1\xad" L"2", L"123456789012345678901", L"1 2", L"\xb2-", L"\x1100\x1163\x11ab", L"\x1160", L"\x115f", L"\x115f\x1160", L"\x1160\x11a8", L"\x1100\x11a8",
		L"\x1161\x1161", L"\x1100\x1161\x1161", L"\x11a8\x11a8",
		L"\x1100\x119e", L"\x1100\x119e\x11ab", L"\x1113\x1161\x11ab", L"\x1100\x1161\x11c3", L"\x1112\x119e", L"\x115f\x1161\x11ab", L"\x1100\x1100\x1161", L"\x1100\xd7b0",
		L"\x1112\x1161\xd7cb", L"\x1113\x11a8", L"\x1113\x1160\x11a8", L"\xac00\x11a8",
		L"\x3042\x3032", L"\x3042\x3034\x3035", L"\x4e00\x3032", L"\x30fc-", L"\xe000\x30fc", L"\xd840\xdc00\x30fc", L"\x378\x30fc", L"\xe49\x30fc", L"\xe40\xe01\x30fc",
		L"\x3042" L"a\x30fc", L"12\x30fc", L"\xff66\xff9e\xff70"};
	static const WCHAR *const hungarian[] = {L"ccs", L"CCS", L"Ccs", L"CcS", L"cCs", L"ddz", L"DDZ", L"Ddz", L"ddzs", L"DDZS", L"Ddzs", L"DdZs", L"dzs", L"DZS", L"Dzs", L"dZs", L"dzS",
		L"ggy", L"GGY", L"Ggy", L"lly", L"Lly",
		L"nny", L"NNY", L"ssz", L"SSZ", L"Ssz", L"tty", L"Tty", L"zzs", L"ZZS", L"Zzs", L"dzsdzs", L"csc", L"cscs", L"cccs", L"ccsz", L"c-cs", L"cc\x301s", L"c\xad" L"cs", L"c\x301s", L"cs\x301"};
	static const DWORD flags[] = {0, SORT_STRINGSORT, NORM_IGNORECASE, NORM_IGNORENONSPACE, NORM_IGNORESYMBOLS, NORM_IGNOREWIDTH, NORM_IGNOREKANATYPE, LINGUISTIC_IGNORECASE,
		LINGUISTIC_IGNOREDIACRITIC, SORT_DIGITSASNUMBERS, NORM_LINGUISTIC_CASING, NORM_IGNORECASE | NORM_IGNOREWIDTH, NORM_IGNORECASE | NORM_IGNOREKANATYPE | NORM_IGNOREWIDTH,
		NORM_IGNORECASE | NORM_IGNORENONSPACE, LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC, LINGUISTIC_IGNORECASE | NORM_IGNOREWIDTH | NORM_IGNOREKANATYPE,
		NORM_IGNORESYMBOLS | SORT_STRINGSORT, NORM_IGNORECASE | NORM_IGNORENONSPACE | NORM_IGNOREKANATYPE | NORM_IGNOREWIDTH | NORM_IGNORESYMBOLS};
	static const WCHAR *const languages[] = {L"arn-CL", L"az-Cyrl", L"ba-RU", L"bg-BG", L"br-FR", L"bs-Cyrl", L"cs-CZ", L"cy-GB", L"da-DK", L"de-DE_phoneb", L"es-419", L"es-ES_tradnl",
		L"et-EE", L"fa-IR", L"fa-AF", L"fi-FI", L"fr-029", L"fy-NL", L"haw-US", L"hsb-DE", L"hu-HU", L"hu-HU_technl", L"is-IS", L"ja-JP", L"ka-GE_modern", L"kk-KZ", L"ko-KP", L"lt-LT",
		L"lv-LV", L"mi-NZ", L"mk-MK", L"moh-CA", L"mt-MT", L"nb-NO", L"pa-Arab", L"pl-PL", L"rm-CH", L"ro-MD", L"sah-RU", L"se-NO", L"se-FI", L"sk-SK", L"sl-SI", L"sq-AL", L"syr-SY",
		L"ti-ER", L"tk-TM", L"tr-CY", L"tt-RU", L"tzm-Arab", L"ug-CN", L"uk-UA", L"ur-IN", L"vi-VN"};
	static const WCHAR *const reversed[] = {L"en-US", L"fr-FR", L"fr-CA", L"oc-FR", L"it-IT"}, *const accents[] = {L"cot\xe9", L"c\xf4te", L"c\xf4t\xe9", L"\xe9" L"a\xe0", L"\xe9-\xe0"};
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	for (int each = 0; each < ARRAYSIZE(flags); ++each) {
		note("flags %x\n", flags[each]);
		for (UINT block = 0; block < 65536; block += 256) {
			note("%x:", block);
			for (UINT unit = block; unit < block + 256; ++unit) {
				const WCHAR one = (WCHAR)unit;
				note(" ");
				write_key(key(L"en-US", flags[each], &one, 1));
			}
			note("\n");
		}
		for (int at = 0; at < ARRAYSIZE(texts); ++at)
			show(L"en-US", flags[each], texts[at]);
	}
	for (int each = 0; each < ARRAYSIZE(reversed); ++each)
		for (int at = 0; at < ARRAYSIZE(accents); ++at)
			show(reversed[each], 0, accents[at]);
	for (int each = 0; each < 3; ++each)
		for (int at = 0; at < ARRAYSIZE(hungarian); ++at)
			show(L"hu-HU", each == 1 ? NORM_IGNORECASE : each == 2 ? NORM_IGNORENONSPACE : 0, hungarian[at]);
	doubled(L"hu-HU");
	doubled(L"hu-HU_technl");
	for (int each = 0; each < ARRAYSIZE(languages); ++each)
		language(languages[each]);
	measured_end();
}
