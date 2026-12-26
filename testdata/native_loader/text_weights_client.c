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
