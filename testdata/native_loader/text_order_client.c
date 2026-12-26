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
