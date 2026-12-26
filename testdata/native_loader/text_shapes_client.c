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
