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

/* A whole text as an edit control reads it: the places of its characters on the line. */
static void strings(void)
{
	static const DWORD wanted[] = {SSA_GLYPHS | SSA_BREAK, SSA_GLYPHS | SSA_BREAK | SSA_RTL, SSA_GLYPHS | SSA_FALLBACK, SSA_GLYPHS | SSA_RTL | SSA_LINK};
	const HDC dc = CreateCompatibleDC(NULL);
	const HFONT font = CreateFontW(-20, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Arial");
	const HGDIOBJ old = SelectObject(dc, font);
	for (int at = 0; at < ARRAYSIZE(texts); ++at) {
		const int length = lstrlenW(texts[at].text);
		for (int kind = 0; kind < ARRAYSIZE(wanted); ++kind) {
			SCRIPT_STRING_ANALYSIS whole = NULL;
			UINT places[64];
			const HRESULT status = ScriptStringAnalyse(dc, texts[at].text, length, length * 3 + 16, -1, wanted[kind], 0, NULL, NULL, NULL, NULL, NULL, &whole);
			note("line %s %d", texts[at].name, kind);
			note(" %x", (UINT)status);
			if (FAILED(status)) {
				note("\n");
				continue;
			}
			const int *const shown = ScriptString_pcOutChars(whole);
			note(" shown %d", shown ? *shown : -1);
			note(" order %x", (UINT)ScriptStringGetOrder(whole, places));
			for (int one = 0; one < length; ++one)
				note(" %d", places[one]);
			const SCRIPT_LOGATTR *const all = ScriptString_pLogAttr(whole);
			note(" breaks");
			if (all)
				show_breaks(all, length);
			else
				note(" none");
			note("\n");
			ScriptStringFree(&whole);
		}
	}
	SelectObject(dc, old);
	DeleteObject(font);
	DeleteDC(dc);
}

/* Letters with marks of their own, and brackets around text of another direction. */
static const WCHAR *const marked[] = {L"e\x0301x", L"ae\x0301x", L"e\x0301 x", L"e\x0301\x0302xy", L"1\x0301" L"2", L"\x0301x", L" \x0301x",
	L"\x03b1\x0301\x03b2", L"\x0435\x0301\x0436", L"e\x20dd" L"f", L"e\xfe0f" L"f", L"e\x0301.x", L"xe\x0301", L"\x05d0\x0301\x05d1", L"\x4e00\x0301\x4e01",
	L"-\x0301-", L"e\x0301" L"f\x0302g", L"e\x1ab0x", L"e\x1dc0x", L"e\xfe20x", L"e\x0483x", L"\x0435\x0483\x0436", L"\x3042\x3099\x3044", L"e\x200dx", L"e\x0301\x0436", L"e\x034fx",
	L"\x0561\x0301\x0562", L"\x10d0\x0301\x10d1", L"e\x0489x", L"a b\x0301 c d", L"\x1e63\x0301x", L"\xd835\xdc00\x0301x", L"!\x0301!", L"\x0100\x0301x"};
static const WCHAR *const bracketed[] = {L"\x05d0(\x05d1)", L"\x05d0(\x05d1) c", L"\x05d0[\x05d1", L"a(\x05d1)", L"\x05d0(1)", L"\x05d0(a)\x05d1", L"\x05d0 (\x05d1 [\x05d2] \x05d3) e",
	L"\x05d0<\x05d1>", L"\x05d0\xab\x05d1\xbb", L"\x05d0(\x05d1.", L"\x05d0!", L"\x05d0)", L"\x05d0(", L"\x05d0 )", L"(\x05d0)", L"(\x05d0) \x05d1", L"\x05d0{\x05d1}", L"\x05d0(\x05d1]", L"\x05d0(\x05d1)!",
	L"\x05d0(\x05d1 a)", L"\x05d0(a \x05d1)", L"a (\x05d1) \x05d2", L"\x0628(\x0628)", L"\x05d0(\x05d1) ", L"\x05d0()", L"\x05d0\x300c\x05d1\x300d", L"\x05d0(\x05d1)1", L"\x05d0(\x05d1)a", L"a(b \x05d0)", L"\x05d0\"\x05d1\"",
	L"\x05d0(\x05d1-", L"\x05d0(\x05d1)\n", L"\x05d0(\x05d1)-c", L"\x05d0((\x05d1))", L"\x05d0(\x05d1)(\x05d2)", L"\x05d0(\x05d1)[1]"};

static void show_marked(void)
{
	for (int way = 0; way < 3; ++way)
		for (int at = 0; at < ARRAYSIZE(marked); ++at) {
			SCRIPT_CONTROL control = {0};
			SCRIPT_STATE state = {0};
			int count = 0;
			if (way == 2)
				state.uBidiLevel = 1;
			const HRESULT status = ScriptItemize(marked[at], lstrlenW(marked[at]), 31, way ? &control : NULL, way ? &state : NULL, items, &count);
			note("%d %d %x", way, at, (UINT)status);
			for (int item = 0; item < count; ++item) {
				note(" | %d", items[item].iCharPos);
				note(" %d", items[item].a.eScript);
				note(" %d", items[item].a.s.uBidiLevel);
			}
			note("\n");
		}
}

static void show_bracketed(void)
{
	for (int way = 0; way < 4; ++way)
		for (int at = 0; at < ARRAYSIZE(bracketed); ++at) {
			SCRIPT_CONTROL control = {0};
			SCRIPT_STATE state = {0};
			int count = 0;
			if (way == 2)
				state.uBidiLevel = 1;
			if (way == 3)
				control.fNeutralOverride = 1;
			const HRESULT status = ScriptItemize(bracketed[at], lstrlenW(bracketed[at]), 31, way ? &control : NULL, way ? &state : NULL, items, &count);
			note("%d %d %x", way, at, (UINT)status);
			for (int item = 0; item < count; ++item) {
				note(" | %d", items[item].iCharPos);
				note(" %d", items[item].a.eScript);
				note(" %d%d", items[item].a.fRTL, items[item].a.fLayoutRTL);
				note(" %d", items[item].a.s.uBidiLevel);
			}
			note("\n");
		}
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	ScriptGetProperties(&scripts, &script_count);
	divide();
	breaks();
	order();
	refusals();
	strings();
	show_marked();
	show_bracketed();
	measured_end();
}
