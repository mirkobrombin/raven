/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* How Uniscribe divides texts: into runs of one script and direction, with the places where lines and words end, and the order runs stand in. */
#include <windows.h>
#include <usp10.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "text_items_answers.inc"
#endif

static const SCRIPT_PROPERTIES **scripts;
static int script_count;
static SCRIPT_ITEM items[64];

static const struct {
	const char *name;
	const WCHAR *text;
} texts[] = {
	{"plain", L"Hello, world 123."},
	{"blanks", L"  a\tb \r\nc"},
	{"hebrew", L"\x05e9\x05dc\x05d5\x05dd \x05e2\x05d5\x05dc\x05dd"},
	{"mixed", L"abc \x05d0\x05d1\x05d2 def"},
	{"mixed numbers", L"\x05d0\x05d1 123 \x05d2\x05d3 45.6 x"},
	{"arabic", L"\x0645\x0631\x062d\x0628\x0627 12 \x0628\x0643"},
	{"arabic digits", L"\x0627\x0644 \x0661\x0662\x0663 abc \x0664"},
	{"marks", L"e\x0301 \x05d1\x05bc \x0628\x064e"},
	{"brackets", L"(\x05d0) [a] {\x05d1 b}"},
	{"embedded", L"a \x202b\x05d0 b\x202c c"},
	{"override", L"a \x202e" L"bcd\x202c e"},
	{"isolate", L"a \x2067\x05d0 b\x2069 c"},
	{"marks of direction", L"a\x200f!\x200e b"},
	{"thai", L"\x0e2a\x0e27\x0e31\x0e2a\x0e14\x0e35 ok"},
	{"hindi", L"\x0928\x092e\x0938\x094d\x0924\x0947 \x0967\x0968"},
	{"indic", L"\x0995\x09be \x0a15 \x0a95 \x0b15 \x0b95 \x0c15 \x0c95 \x0d15 \x0d9a"},
	{"east", L"\x4e2d\x6587\x3001\x304b\x30ab\xac00 abc"},
	{"greek", L"\x03b1\x03b2 \x0434\x0430 \x0561\x0562"},
	{"signs", L"$5 + 3% = \x20ac" L"8, #1"},
	{"numbers", L"12 34/56 1,234.5"},
	{"pairs", L"a\xd83d\xde00" L"b\xd800" L"c"},
	{"private", L"\xe000 a \xfffd\xffff"},
	{"controls", L"a\x0001" L"b\x007f" L"c\x00ad" L"d"},
	{"joiners", L"\x0628\x200d \x0915\x094d\x200c\x0937"},
	{"quotes", L"\"\x05d0\x05d1\" 'a' \x2019\x05d2"},
	{"dates", L"\x05d0 1/2/2003 \x05d1"},
	{"paragraphs", L"\x05d0\x05d1\r\nabc \x05d2\n1 \x05d3"},
	{"tibetan", L"\x0f56\x0f7c\x0f51\x0f0b \x1019 \x1780\x17b6 \x1820 \x12a0"},
	{"syriac", L"\x0710\x0712 \x0780\x07a6 \x07ca"}
};

static const struct {
	const char *name;
	SCRIPT_CONTROL control;
	SCRIPT_STATE state;
} settings[] = {
	{"left", {0}, {0}},
	{"right", {0}, {.uBidiLevel = 1}},
	{"override left", {0}, {.fOverrideDirection = 1}},
	{"override right", {0}, {.uBidiLevel = 1, .fOverrideDirection = 1}},
	{"arabic numbers", {0}, {.uBidiLevel = 1, .fArabicNumContext = 1}},
	{"national digits", {.uDefaultLanguage = LANG_ARABIC}, {.fDigitSubstitute = 1}},
	{"digits by context", {.uDefaultLanguage = LANG_HINDI, .fContextDigits = 1}, {.fDigitSubstitute = 1}},
	{"no swapping", {0}, {.uBidiLevel = 1, .fInhibitSymSwap = 1}},
	{"numbers apart", {.fNumericOverride = 1}, {0}},
	{"links", {.fLinkStringBefore = 1, .fLinkStringAfter = 1}, {0}},
	{"level 3", {0}, {.uBidiLevel = 3}},
	{"neutrals", {.fNeutralOverride = 1}, {0}},
	{"legacy", {.fLegacyBidiClass = 1}, {0}},
	{"merged neutrals", {.fMergeNeutralItems = 1}, {0}}
};

static void show_items(const char *name, HRESULT status, int count)
{
	note(" %s %x %d", name, (UINT)status, count);
	if (FAILED(status)) {
		note("\n");
		return;
	}
	for (int at = 0; at <= count; ++at) {
		const SCRIPT_ANALYSIS a = items[at].a;
		if (at < count) {
			const SCRIPT_PROPERTIES *const kind = scripts[a.eScript];
			note(" | %d %x", items[at].iCharPos, kind->langid);
			note("/%x%s", kind->bCharSet, kind->fNumeric ? "n" : "");
			note(" %d%d%d", a.fRTL, a.fLayoutRTL, a.fLinkBefore);
			note("%d%d%d", a.fLinkAfter, a.fLogicalOrder, a.fNoGlyphIndex);
			note(" %d:%d%d", a.s.uBidiLevel, a.s.fOverrideDirection, a.s.fInhibitSymSwap);
			note("%d%d%d", a.s.fCharShape, a.s.fDigitSubstitute, a.s.fInhibitLigate);
			note("%d%d%d", a.s.fDisplayZWG, a.s.fArabicNumContext, a.s.fGcpClusters);
		} else
			note(" | %d", items[at].iCharPos);
	}
	note("\n");
}

static void divide(void)
{
	for (int at = 0; at < ARRAYSIZE(texts); ++at) {
		note("%s\n", texts[at].name);
		for (int kind = 0; kind < ARRAYSIZE(settings); ++kind) {
			int count = 0;
			const HRESULT status = ScriptItemize(texts[at].text, lstrlenW(texts[at].text), ARRAYSIZE(items), &settings[kind].control, &settings[kind].state, items, &count);
			show_items(settings[kind].name, status, count);
		}
		int count = 0;
		const HRESULT status = ScriptItemize(texts[at].text, lstrlenW(texts[at].text), ARRAYSIZE(items), NULL, NULL, items, &count);
		show_items("alone", status, count);
	}
}

static void show_breaks(const SCRIPT_LOGATTR *all, int length)
{
	for (int at = 0; at < length; ++at)
		note(" %d%d%d%d%d", all[at].fSoftBreak, all[at].fWhiteSpace, all[at].fCharStop, all[at].fWordStop, all[at].fInvalid);
}

static void breaks(void)
{
	for (int at = 0; at < ARRAYSIZE(texts); ++at) {
		SCRIPT_LOGATTR all[64];
		int count = 0;
		note("breaks %s", texts[at].name);
		if (FAILED(ScriptItemize(texts[at].text, lstrlenW(texts[at].text), ARRAYSIZE(items), &settings[0].control, &settings[0].state, items, &count)))
			count = 0;
		for (int item = 0; item < count; ++item) {
			const int first = items[item].iCharPos, length = items[item + 1].iCharPos - first;
			ZeroMemory(all, sizeof all);
			const HRESULT status = ScriptBreak(texts[at].text + first, length, &items[item].a, all);
			note(" | %x", (UINT)status);
			show_breaks(all, length);
		}
		note("\n");
	}
}

static void order(void)
{
	static const struct {
		int count;
		BYTE levels[8];
	} runs[] = {{1, {0}}, {1, {1}}, {3, {0, 1, 0}}, {3, {1, 2, 1}}, {4, {0, 1, 2, 1}}, {5, {1, 1, 2, 2, 1}}, {6, {0, 1, 1, 2, 1, 0}}, {4, {2, 2, 1, 1}}, {8, {0, 1, 2, 3, 3, 2, 1, 0}}};
	for (int at = 0; at < ARRAYSIZE(runs); ++at) {
		int seen[8] = {0}, places[8] = {0};
		const HRESULT status = ScriptLayout(runs[at].count, runs[at].levels, seen, places);
		note("order %d %x", at, (UINT)status);
		for (int run = 0; run < runs[at].count; ++run)
			note(" %d", seen[run]);
		note(" /");
		for (int run = 0; run < runs[at].count; ++run)
			note(" %d", places[run]);
		note("\n");
	}
	const BYTE level = 0;
	int one = 7;
	note("order of nothing %x", (UINT)ScriptLayout(0, &level, &one, NULL));
	note(" %x", (UINT)ScriptLayout(1, NULL, &one, NULL));
	note(" %x", (UINT)ScriptLayout(1, &level, NULL, NULL));
	note(" %x\n", (UINT)ScriptLayout(1, &level, &one, NULL));
}

static void refusals(void)
{
	int count = 7;
	note("refused %x", (UINT)ScriptItemize(NULL, 1, 8, NULL, NULL, items, &count));
	note(" %x", (UINT)ScriptItemize(L"a", 0, 8, NULL, NULL, items, &count));
	note(" %x", (UINT)ScriptItemize(L"a", 1, 1, NULL, NULL, items, &count));
	note(" %x", (UINT)ScriptItemize(L"a", 1, 8, NULL, NULL, NULL, &count));
	note(" %x", (UINT)ScriptItemize(L"a", 1, 8, NULL, NULL, items, NULL));
	note(" %x", (UINT)ScriptItemize(L"a\x05d0", 2, 2, NULL, NULL, items, &count));
	note(" %x", (UINT)ScriptItemize(L"a\x05d0", 2, 3, NULL, NULL, items, &count));
	note(" %d\n", count);
	SCRIPT_LOGATTR all[4];
	SCRIPT_ANALYSIS a = {0};
	note("breaks refused %x", (UINT)ScriptBreak(NULL, 1, &a, all));
	note(" %x", (UINT)ScriptBreak(L"a", 0, &a, all));
	note(" %x", (UINT)ScriptBreak(L"a", 1, NULL, all));
	note(" %x", (UINT)ScriptBreak(L"a", 1, &a, NULL));
	note(" %x\n", (UINT)ScriptBreak(L"a", -1, &a, all));
}
