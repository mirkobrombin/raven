/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* How Uniscribe gives the glyphs of texts written from either side, and finds the places of their characters. */
#include <windows.h>
#include <usp10.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "text_shapes_answers.inc"
#endif

static HDC dc;
static SCRIPT_CACHE cache;
static SCRIPT_ITEM items[32];

static const struct {
	const char *name;
	const WCHAR *text;
} texts[] = {
	{"plain", L"ab c"},
	{"hebrew", L"\x05e9\x05dc\x05d5\x05dd"},
	{"points", L"\x05d1\x05bc\x05d2"},
	{"arabic", L"\x0645\x0631\x062d\x0628\x0627"},
	{"arabic word", L"\x0628\x0628\x0628 \x0628"},
	{"lam alef", L"\x0628\x0644\x0627\x0628"},
	{"arabic marks", L"\x0628\x064e\x0628"},
	{"arabic digits", L"\x0661\x0662"},
	{"joiner", L"\x0628\x200d"},
	{"apart", L"\x0628\x200c\x0628"},
	{"stretched", L"\x0628\x0640\x0628"},
	{"brackets", L"\x05d0(\x05d1)"},
	{"accent", L"e\x0301x"},
	{"controls", L"\x200f"},
	{"tab", L"\t"},
	{"persian", L"\x06a9\x06cc\x0686"}
};

/* A glyph is told by the character that has it: of the text, or a form made for display. */
static void show_glyph(WORD glyph, const WCHAR *text, int length)
{
	static WORD forms[0x1b0], more[0xb0];
	static BOOL ready;
	WORD own[16];
	if (!ready) {
		WCHAR all[0x1b0];
		for (int at = 0; at < 0x1b0; ++at)
			all[at] = (WCHAR)(0xfb50 + at);
		GetGlyphIndicesW(dc, all, 0x1b0, forms, GGI_MARK_NONEXISTING_GLYPHS);
		for (int at = 0; at < 0x90; ++at)
			all[at] = (WCHAR)(0xfe70 + at);
		GetGlyphIndicesW(dc, all, 0x90, more, GGI_MARK_NONEXISTING_GLYPHS);
		ready = TRUE;
	}
	GetGlyphIndicesW(dc, text, length, own, GGI_MARK_NONEXISTING_GLYPHS);
	for (int at = 0; at < length; ++at)
		if (own[at] == glyph && glyph != 0xffff) {
			note(" =%x", text[at]);
			return;
		}
	for (int at = 0; at < 0x90; ++at)
		if (more[at] == glyph) {
			note(" %x", 0xfe70 + at);
			return;
		}
	for (int at = 0; at < 0x1b0; ++at)
		if (forms[at] == glyph) {
			note(" %x", 0xfb50 + at);
			return;
		}
	static const WCHAR others[] = {'(', ')', ' ', 0x200b, 0x25cc};
	GetGlyphIndicesW(dc, others, ARRAYSIZE(others), own, GGI_MARK_NONEXISTING_GLYPHS);
	for (int at = 0; at < ARRAYSIZE(others); ++at)
		if (own[at] == glyph) {
			note(" other %x", others[at]);
			return;
		}
	note(" ?");
}

static void shape(BOOL logical)
{
	for (int at = 0; at < ARRAYSIZE(texts); ++at) {
		const int length = lstrlenW(texts[at].text);
		SCRIPT_CONTROL control = {0};
		SCRIPT_STATE state = {0};
		int count = 0;
		if (FAILED(ScriptItemize(texts[at].text, length, 31, &control, &state, items, &count)))
			continue;
		for (int item = 0; item < count; ++item) {
			const WCHAR *const text = texts[at].text + items[item].iCharPos;
			const int characters = items[item + 1].iCharPos - items[item].iCharPos;
			WORD glyphs[32] = {0}, clusters[16] = {0};
			SCRIPT_VISATTR kinds[32] = {0};
			int advances[32] = {0}, made = 0;
			GOFFSET offsets[32] = {0};
			ABC box = {0};
			SCRIPT_ANALYSIS a = items[item].a;
			a.fLogicalOrder = logical;
			const HRESULT status = ScriptShape(dc, &cache, text, characters, 32, &a, glyphs, clusters, kinds, &made);
			note("%s %d %x %d:", texts[at].name, item, (UINT)status, made);
			note(" %d%d", a.fNoGlyphIndex, a.fLogicalOrder);
			if (FAILED(status)) {
				note("\n");
				continue;
			}
			for (int glyph = 0; glyph < made; ++glyph) {
				show_glyph(glyphs[glyph], text, characters);
				note("/%d%d%d", kinds[glyph].uJustification, kinds[glyph].fClusterStart, kinds[glyph].fDiacritic);
				note("%d%d", kinds[glyph].fZeroWidth, kinds[glyph].fReserved);
			}
			note(" clusters");
			for (int one = 0; one < characters; ++one)
				note(" %d", clusters[one]);
			const HRESULT placed = ScriptPlace(dc, &cache, glyphs, made, kinds, &a, advances, offsets, &box);
			int total = 0;
			for (int glyph = 0; glyph < made; ++glyph)
				total += advances[glyph];
			note(" placed %x", (UINT)placed);
			note(" sum %d wide", (int)(total == box.abcA + (int)box.abcB + box.abcC));
			for (int glyph = 0; glyph < made; ++glyph)
				note(" %d", advances[glyph] > 0);
			note("\n");
		}
	}
}

typedef struct {
	const char *name;
	int characters, glyphs;
	BOOL right;
	WORD clusters[8];
	int advances[8];
	BYTE starts[8];
} line;

static const line lines[] = {
	{"left", 4, 4, FALSE, {0, 1, 2, 3}, {10, 11, 5, 8}, {1, 1, 1, 1}},
	{"right", 4, 4, TRUE, {3, 2, 1, 0}, {10, 11, 5, 8}, {1, 1, 1, 1}},
	{"left clusters", 5, 4, FALSE, {0, 0, 2, 3, 3}, {10, 2, 9, 12}, {1, 0, 1, 1}},
	{"right clusters", 5, 4, TRUE, {3, 3, 2, 1, 1}, {10, 2, 9, 12}, {0, 1, 1, 1}},
	{"right wide", 3, 2, TRUE, {1, 1, 0}, {7, 15}, {1, 1}}
};

static void places(void)
{
	for (int at = 0; at < ARRAYSIZE(lines); ++at) {
		const line *const one = &lines[at];
		SCRIPT_VISATTR kinds[8] = {0};
		SCRIPT_ANALYSIS a = {0};
		a.fRTL = a.fLayoutRTL = one->right;
		a.s.uBidiLevel = one->right;
		for (int glyph = 0; glyph < one->glyphs; ++glyph) {
			kinds[glyph].fClusterStart = one->starts[glyph];
			kinds[glyph].uJustification = SCRIPT_JUSTIFY_CHARACTER;
		}
		for (int order = 0; order < (one->right ? 1 : 2); ++order) {
			a.fLogicalOrder = order;
			note("%s %d x", one->name, order);
			for (int position = -1; position <= one->characters + 1; ++position)
				for (int edge = 0; edge < 2; ++edge) {
					int x = -77;
					const HRESULT status = ScriptCPtoX(position, edge, one->characters, one->glyphs, one->clusters, kinds, one->advances, &a, &x);
					note(" %x/%d", (UINT)status, x);
				}
			note("\n");
			note("%s %d at", one->name, order);
			for (int x = -3; x <= 40; ++x) {
				int position = -77, trailing = -77;
				const HRESULT status = ScriptXtoCP(x, one->characters, one->glyphs, one->clusters, kinds, one->advances, &a, &position, &trailing);
				if (status)
					note(" %x", (UINT)status);
				note(" %d.%d", position, trailing);
			}
			note("\n");
			int widths[8] = {0};
			note("%s", one->name);
			note(" %d", order);
			note(" widths %x", (UINT)ScriptGetLogicalWidths(&a, one->characters, one->glyphs, one->advances, one->clusters, kinds, widths));
			for (int character = 0; character < one->characters; ++character)
				note(" %d", widths[character]);
			int wanted[8] = {20, 1, 9, 4, 30}, justified[8] = {0};
			ABC box = {1, 40, 2};
			note(" applied %x", (UINT)ScriptApplyLogicalWidth(wanted, one->characters, one->glyphs, one->clusters, kinds, one->advances, &a, &box, justified));
			for (int glyph = 0; glyph < one->glyphs; ++glyph)
				note(" %d", justified[glyph]);
			note(" box %d %d %d\n", box.abcA, box.abcB, box.abcC);
		}
	}
}

static void properties(void)
{
	static const LCID locales[] = {MAKELANGID(LANG_ENGLISH, 1), MAKELANGID(LANG_ARABIC, 1), MAKELANGID(LANG_THAI, 1), MAKELANGID(LANG_HINDI, 1), MAKELANGID(LANG_PERSIAN, 1), MAKELANGID(LANG_HEBREW, 1), LOCALE_USER_DEFAULT};
	for (int at = 0; at < ARRAYSIZE(locales); ++at) {
		SCRIPT_DIGITSUBSTITUTE digits = {0};
		SCRIPT_CONTROL control = {0};
		SCRIPT_STATE state = {0};
		const HRESULT status = ScriptRecordDigitSubstitution(locales[at], &digits);
		note("digits %d %x %x", at, (UINT)status, digits.NationalDigitLanguage);
		note(" %x %d", digits.TraditionalDigitLanguage, digits.DigitSubstitute);
		note(" applied %x", (UINT)ScriptApplyDigitSubstitution(&digits, &control, &state));
		note(" %x %d%d", control.uDefaultLanguage, control.fContextDigits, state.fDigitSubstitute);
		for (int kind = 0; kind < 5; ++kind) {
			digits.DigitSubstitute = kind;
			ZeroMemory(&control, sizeof control);
			ZeroMemory(&state, sizeof state);
			note(" %x", (UINT)ScriptApplyDigitSubstitution(&digits, &control, &state));
			note(":%x %d%d", control.uDefaultLanguage, control.fContextDigits, state.fDigitSubstitute);
		}
		note("\n");
	}
}

/* Which texts are complex, by their first character. */
static void complex(void)
{
	static const DWORD flags[] = {SIC_COMPLEX, SIC_ASCIIDIGIT, SIC_NEUTRAL};
	for (int kind = 0; kind < ARRAYSIZE(flags); ++kind) {
		HRESULT last = 0;
		int first = 0;
		for (int unit = 0; unit <= 0x10000; ++unit) {
			const WCHAR text = (WCHAR)unit;
			const HRESULT now = unit < 0x10000 ? ScriptIsComplex(&text, 1, flags[kind]) : -1;
			if (unit && now != last) {
				note("complex %x: %x-%x %x\n", flags[kind], first, unit - 1, (UINT)last);
				first = unit;
			}
			last = now;
		}
	}
}

/* The names of scripts in the tables of fonts. */
static void tags(void)
{
	static const WCHAR all[] = L"A1.\x0394\x0416\x0531\x05d0\x0627\x0661\x06f1\x0710\x0780\x07ca\x0905\x0966\x0985\x09e6\x0a05\x0a66\x0a85\x0ae6\x0b05\x0b66\x0b85\x0be6\x0c05\x0c66\x0c85\x0ce6\x0d05\x0d66\x0d85"
		L"\x0e01\x0e51\x0e81\x0ed1\x0f40\x0f21\x1000\x1040\x10a0\x1100\x1200\x13a0\x1401\x1681\x16a0\x1780\x17e1\x1820\x1811\x1950\x1980\x1a00\x20ac\x2200\x2801\x2c80\x2d30\x3042\x30a2\x3105\x4e00\xa000\xac00"
		L"\xe000\xff21\xff66\x200e\n";
	for (int at = 0; all[at]; ++at) {
		OPENTYPE_TAG names[8] = {0};
		SCRIPT_CONTROL control = {0};
		SCRIPT_STATE state = {0};
		int count = -1;
		const HRESULT status = ScriptItemizeOpenType(&all[at], 1, 7, &control, &state, items, names, &count);
		note("tag %x %x %d", all[at], (UINT)status, count);
		note(" %x %x\n", items[0].a.eScript, (UINT)names[0]);
	}
	OPENTYPE_TAG name = 0;
	int count = -1;
	note("tags refused %x", (UINT)ScriptItemizeOpenType(all, 1, 7, NULL, NULL, items, NULL, &count));
	note(" %x", (UINT)ScriptItemizeOpenType(all, 1, 7, NULL, NULL, items, &name, NULL));
	note(" %d %x\n", count, (UINT)name);
}

/* Whole lines: where each character stands, told by who comes before whom. */
static void whole(void)
{
	static const WCHAR *const all[] = {L"abc \x05d0\x05d1 def", L"\x05d0\x05d1 12 c", L"\x0628\x0628 (a)"};
	for (int at = 0; at < ARRAYSIZE(all); ++at)
		for (int kind = 0; kind < 2; ++kind) {
			SCRIPT_STRING_ANALYSIS held = NULL;
			const int length = lstrlenW(all[at]);
			int widths[16] = {0}, edges[17][2], total;
			note("whole %d", at);
			note(" %d", kind);
			note(" %x", (UINT)ScriptStringAnalyse(dc, all[at], length, 64, -1, SSA_GLYPHS | (kind ? SSA_RTL : 0), 0, NULL, NULL, NULL, NULL, NULL, &held));
			if (!held) {
				note("\n");
				continue;
			}
			ScriptStringGetLogicalWidths(held, widths);
			for (int one = 0; one < length; ++one) {
				ScriptStringCPtoX(held, one, FALSE, &edges[one][0]);
				ScriptStringCPtoX(held, one, TRUE, &edges[one][1]);
				int before = 0;
				for (int other = 0; other < length; ++other) {
					int place = 0;
					ScriptStringCPtoX(held, other, FALSE, &place);
					before += place < edges[one][0];
				}
				note(" %d%s", before, edges[one][1] < edges[one][0] ? "<" : ">");
				total = edges[one][1] - edges[one][0];
				if ((total < 0 ? -total : total) != widths[one])
					note("!");
				int position = -1, trailing = -1;
				ScriptStringXtoCP(held, (edges[one][0] + edges[one][1]) / 2 + (edges[one][1] < edges[one][0] ? 1 : -1), &position, &trailing);
				note("%d.%d", position, trailing);
			}
			note("\n");
			ScriptStringFree(&held);
		}
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	dc = CreateCompatibleDC(NULL);
	const HFONT font = CreateFontW(-32, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Arial");
	const HGDIOBJ old = SelectObject(dc, font);
	shape(FALSE);
	shape(TRUE);
	places();
	properties();
	complex();
	tags();
	whole();
	ScriptFreeCache(&cache);
	SelectObject(dc, old);
	DeleteObject(font);
	DeleteDC(dc);
	measured_end();
}
