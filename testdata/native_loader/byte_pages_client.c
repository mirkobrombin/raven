/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Every byte of the code pages of one byte as a character and back, also with the bytes that a page leaves without one. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "byte_pages_answers.inc"
#endif

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	static const UINT pages[] = {37,500,737,775,852,855,857,860,861,862,863,864,865,866,869,874,875,1026,10000,10006,10007,10029,10079,10081,20866,21866,28592,28593,28594,28595,28596,28597,28598,28599,28603,28605};
	for (int p = 0; p < ARRAYSIZE(pages); ++p) {
		CPINFOEXW info = {0}; const BOOL there = GetCPInfoExW(pages[p], 0, &info);
		note("page %u %d %u %02x %x\n", pages[p], there, info.MaxCharSize, info.DefaultChar[0], info.UnicodeDefaultChar);
		for (int b = 0; there && b < 256; ++b) {
			const char byte = (char)b; WCHAR out[2] = {0x5555, 0x5555}; char back[4] = {0}; BOOL used = 0;
			const int n = MultiByteToWideChar(pages[p], 0, &byte, 1, out, 2); SetLastError(0);
			const int strict = MultiByteToWideChar(pages[p], MB_ERR_INVALID_CHARS, &byte, 1, NULL, 0); const DWORD error = strict ? 0 : GetLastError();
			const int m = WideCharToMultiByte(pages[p], 0, out, 1, back, 4, NULL, &used);
			note("%02x %04x %d %d %lu %d %02x %d%c", b, out[0], n, strict, error, m, (BYTE)back[0], used, b % 16 == 15 ? '\n' : ' ');
		}
	}
	measured_end();
}
