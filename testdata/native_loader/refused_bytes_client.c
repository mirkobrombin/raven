/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What is left in the caller's room when bytes of no character are refused, and what is written when they are not. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "refused_bytes_answers.inc"
#endif

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	static const char *const texts[] = {"A\x82", "A\xa0" "B", "\xa0", "AB\x82\x20" "C", "A\xa0\x82", "A\xff", "AB\xa0\xa0" "C", "A\x81"};
	static const UINT pages[] = {932, 936, 949, 950, 65001, 1252, 874, 1253, 1255};
	for (int p = 0; p < ARRAYSIZE(pages); ++p)
		for (int t = 0; t < ARRAYSIZE(texts); ++t)
			for (int f = 0; f < 2; ++f) {
				WCHAR out[8];
				for (int i = 0; i < 8; ++i) out[i] = 0x5555;
				SetLastError(0);
				const int count = MultiByteToWideChar(pages[p], f ? MB_ERR_INVALID_CHARS : 0, texts[t], lstrlenA(texts[t]), out, 8), asked = MultiByteToWideChar(pages[p], f ? MB_ERR_INVALID_CHARS : 0, texts[t], lstrlenA(texts[t]), NULL, 0);
				note("%u %d %d: %d %d %lu %x %x %x %x %x\n", pages[p], t, f, count, asked, GetLastError(), out[0], out[1], out[2], out[3], out[4]);
			}
	measured_end();
}
