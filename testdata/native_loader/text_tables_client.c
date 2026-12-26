/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The tables of characters: cases, classes, which bytes a code page of two byte characters takes and what fits what a page lacks. */
#include <windows.h>
#ifndef SHOW_LINES
#include "text_tables_answers.inc"
#endif
#include "measured_lines.h"
static WCHAR every[65536], made[65536];
static WORD kinds[65536];
static void cases(DWORD flags)
{
	const int count = LCMapStringEx(L"en-US", flags, every, 65536, made, 65536, NULL, NULL, 0);
	note("case %x count %d\n", (UINT)flags, count);
	int in_line = 0;
	for (UINT at = 0; at < 65536; ++at)
		if (made[at] != every[at]) {
			note("%x>%x ", at, made[at]);
			if (++in_line % 40 == 0)
				note("\n");
		}
	note("\n");
}
static void types(DWORD kind)
{
	note("type %u ok %d\n", (UINT)kind, GetStringTypeW(kind, every, 65536, kinds));
	UINT begin = 0;
	int in_line = 0;
	for (UINT at = 1; at <= 65536; ++at)
		if (at == 65536 || kinds[at] != kinds[begin]) {
			note("%x-%x:%x ", begin, at - 1, kinds[begin]);
			if (++in_line % 40 == 0)
				note("\n");
			begin = at;
		}
	note("\n");
}
static void bytes(UINT page)
{
	note("page %u\n", page);
	for (UINT at = 128; at < 256; ++at) {
		const char one = (char)at;
		WCHAR wide[4] = {0}, strict[4] = {0};
		const int plain = MultiByteToWideChar(page, 0, &one, 1, wide, 4), checked = MultiByteToWideChar(page, 8, &one, 1, strict, 4);
		note("%x:%d/%x/%d/%x ", at, plain, wide[0], checked, strict[0]);
	}
	note("\n");
	UINT count[8] = {0};
	for (UINT lead = 129; lead < 255; ++lead) {
		char pair[2] = {(char)lead};
		WCHAR wide[4] = {0};
		if (!IsDBCSLeadByteEx(page, (BYTE)lead))
			continue;
		note("lead %x:", lead);
		int before = -1;
		for (UINT trail = 1; trail < 256; ++trail) {
			WCHAR strict[4] = {0};
			pair[1] = (char)trail;
			wide[0] = wide[1] = 0;
			const int plain = MultiByteToWideChar(page, 0, pair, 2, wide, 4), checked = MultiByteToWideChar(page, 8, pair, 2, strict, 4);
			const int shape = plain == 1 && checked == 1 && wide[0] == 0x30fb ? 1 : plain == 1 && checked == 1 ? 0 : plain == 1 ? 2 : checked ? 3 : 4;
			++count[shape];
			if (shape != before)
				note(" %x=%d", trail, shape);
			before = shape;
			if (shape && (count[shape] == 1 || count[shape] == 100))
				note("(%d %x %x %d)", plain, wide[0], wide[1], checked);
		}
		note("\n");
	}
}
static void best(UINT page)
{
	note("best %u\n", page);
	int in_line = 0;
	for (UINT at = 128; at < 65536; ++at) {
		const WCHAR one = (WCHAR)at;
		char out[8] = {0}, exact[8] = {0};
		BOOL lost = FALSE, lost_exact = FALSE;
		const int size = WideCharToMultiByte(page, 0, &one, 1, out, 8, NULL, &lost);
		WideCharToMultiByte(page, WC_NO_BEST_FIT_CHARS, &one, 1, exact, 8, NULL, &lost_exact);
		if (lost_exact && (!lost || out[0] != '?')) {
			note("%x>%x%s ", at, size == 2 ? (BYTE)out[0] << 8 | (BYTE)out[1] : (BYTE)out[0], lost ? "!" : "");
			if (++in_line % 40 == 0)
				note("\n");
		}
	}
	note("\n");
}
void raven_entry(void)
{
	static const UINT doubles[] = {932, 936, 949, 950}, singles[] = {20127, 28591, 1250, 1251, 1252, 1253, 1254, 1255, 1256, 1257, 1258, 874, 437, 850, 932, 936, 949, 950};
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	for (UINT at = 0; at < 65536; ++at)
		every[at] = (WCHAR)at;
	cases(LCMAP_UPPERCASE);
	cases(LCMAP_LOWERCASE);
	cases(LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING);
	cases(LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING);
	types(CT_CTYPE1);
	types(CT_CTYPE2);
	types(CT_CTYPE3);
	for (int at = 0; at < ARRAYSIZE(doubles); ++at)
		bytes(doubles[at]);
	for (int at = 0; at < ARRAYSIZE(singles); ++at)
		best(singles[at]);
	measured_end();
}
