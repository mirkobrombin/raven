/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Contexts that draw in memory of the program, as Direct3D gives for its surfaces. */
#include <windows.h>
#include "measured_lines.h"
#include "memory_dc_answers.inc"

/* D3DKMT_CREATEDCFROMMEMORY and D3DKMT_DESTROYDCFROMMEMORY */
struct made {
	void *memory;
	UINT format, width, height, pitch;
	HDC like;
	PALETTEENTRY *colours;
	HDC dc;
	HANDLE bitmap;
};

struct unmade {
	HDC dc;
	HANDLE bitmap;
};

typedef LONG (WINAPI *make_call)(struct made *made);
typedef LONG (WINAPI *unmake_call)(const struct unmade *unmade);

static BYTE memory[4096];

static DWORD sum(void)
{
	DWORD value = 2166136261u;
	for (int index = 0; index < (int)sizeof memory; ++index)
		value = (value ^ memory[index]) * 16777619u;
	return value;
}

static void draw(make_call make, unmake_call unmake)
{
	static const UINT formats[] = {20, 21, 22, 23, 24, 25, 26, 30, 41, 28, 31, 50, 0}, sizes[] = {3, 4, 4, 2, 2, 2, 2, 2, 1, 1, 4, 1, 1};
	static PALETTEENTRY colours[256];
	const HDC like = CreateCompatibleDC(NULL);
	for (int index = 0; index < 256; ++index)
		colours[index] = (PALETTEENTRY){(BYTE)index, (BYTE)(255 - index), (BYTE)(index * 3), 0};
	for (int index = 0; index < (int)ARRAYSIZE(formats); ++index) {
		struct made made = {.memory = memory, .format = formats[index], .width = 13, .height = 7, .pitch = 64, .like = like, .colours = formats[index] == 41 ? colours : NULL};
		for (int at = 0; at < (int)sizeof memory; ++at)
			memory[at] = (BYTE)(at * 7);
		const LONG status = make(&made);
		note("format %d: %x", (int)formats[index], status);
		if (status) {
			note("\n");
			continue;
		}
		DIBSECTION section = {0};
		note(" %d %d", made.dc != NULL, GetCurrentObject(made.dc, OBJ_BITMAP) == made.bitmap);
		note(" %d", GetObjectW(made.bitmap, sizeof section, &section) == sizeof section);
		note(" %dx%d", (int)section.dsBm.bmWidth, (int)section.dsBm.bmHeight);
		note(" %d by %d", section.dsBm.bmBitsPixel, (int)section.dsBm.bmWidthBytes);
		note(" kind %d", (int)section.dsBmih.biCompression);
		note(" there %d\n", section.dsBm.bmBits == memory);
		/* What was in the memory is in the context, and what is drawn goes back. */
		note("  before %x", GetPixel(made.dc, 2, 1));
		const RECT part = {1, 1, 5, 4};
		const HBRUSH brush = CreateSolidBrush(RGB(0x50, 0xa0, 0xf0));
		FillRect(made.dc, &part, brush);
		DeleteObject(brush);
		SetPixel(made.dc, 12, 6, RGB(255, 255, 255));
		note(" after %x %x", GetPixel(made.dc, 2, 1), GetPixel(made.dc, 12, 6));
		GdiFlush();
		DWORD first = 0;
		CopyMemory(&first, memory + 64 + 2 * sizes[index], sizes[index]);
		note(" there %x", first);
		const struct unmade unmade = {made.dc, made.bitmap};
		note(" undone %x", unmake(&unmade));
		note(" again %x\n", unmake(&unmade));
		note("  sum %x\n", sum());
	}
	DeleteDC(like);
}

static void refusals(make_call make, unmake_call unmake)
{
	const HDC like = CreateCompatibleDC(NULL);
	const struct made usual = {.memory = memory, .format = 21, .width = 9, .height = 5, .pitch = 36, .like = like};
	for (int index = 0; index < 11; ++index) {
		struct made made = usual;
		switch (index) {
		case 1: made.memory = NULL; break;
		case 2: made.width = 0; break;
		case 3: made.height = 0; break;
		case 4: made.pitch = 35; break;
		case 5: made.pitch = 32; break;
		case 6: made.pitch = 38; break;
		case 7: made.like = NULL; break;
		case 8: made.like = (HDC)0x1234; break;
		case 9: made.format = 41; made.pitch = 12; break;
		case 10: made.memory = memory + 2; break;
		}
		made.dc = (HDC)5;
		made.bitmap = (HANDLE)5;
		const LONG status = make(&made);
		note("refusal %d: %x", index, status);
		note(" %d\n", made.dc == (HDC)5);
		if (!status) {
			const struct unmade unmade = {made.dc, made.bitmap};
			unmake(&unmade);
		}
	}
	const struct unmade none = {NULL, NULL}, other = {like, GetStockObject(SYSTEM_FONT)};
	note("nothing %x", unmake(&none));
	note(" other %x\n", unmake(&other));
	DeleteDC(like);
}

int raven_entry(void)
{
	const HMODULE gdi = LoadLibraryW(L"gdi32.dll");
	const make_call make = (make_call)(void *)GetProcAddress(gdi, "D3DKMTCreateDCFromMemory");
	const unmake_call unmake = (unmake_call)(void *)GetProcAddress(gdi, "D3DKMTDestroyDCFromMemory");
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	if (make && unmake) {
		draw(make, unmake);
		refusals(make, unmake);
	} else {
		note("no contexts over memory\n");
	}
	measured_end();
	return 0;
}
