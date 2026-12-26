/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* How the helper libraries of Direct3D 9 and 10 lay out text: every letter is a box of a known width, and the sprite they draw with is one that
 * writes down what it is asked. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#if DIRECT3D == 9
#include <d3dx9.h>
#else
#include "../../native/guest/raven-d3dx11/drawing.h"
#endif
/* Windows without a card draws by the processor. */
#ifdef SHOW_LINES
#define KIND D3D10_DRIVER_TYPE_WARP
#else
#define KIND D3D10_DRIVER_TYPE_HARDWARE
#endif
#include "made_font.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#if DIRECT3D == 9
#include "helper_text9_answers.inc"
#else
#include "helper_text10_answers.inc"
#endif
#endif

#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)

static int thousandths(float value) { return (int)(value * 1000 + (value < 0 ? -0.5f : 0.5f)); }

#if DIRECT3D == 9
typedef ID3DXFont font_type;
typedef ID3DXSprite sprite_type;
typedef IDirect3DDevice9 any_device;
#define COLOR 0xff804020
#define CREATE_FONT D3DXCreateFontW

#define SAID(name, arguments) static HRESULT WINAPI sprite_##name arguments { note(" " #name); return S_OK; }
static HRESULT WINAPI sprite_query(ID3DXSprite *self, REFIID iid, void **out) { *out = NULL; note(" query"); return E_NOINTERFACE; }
static ULONG WINAPI sprite_add(ID3DXSprite *self) { note(" add"); return 2; }
static ULONG WINAPI sprite_leave(ID3DXSprite *self) { note(" leave"); return 1; }
SAID(device, (ID3DXSprite *self, IDirect3DDevice9 **out))
SAID(transform, (ID3DXSprite *self, D3DXMATRIX *out))
SAID(set_transform, (ID3DXSprite *self, const D3DXMATRIX *matrix))
SAID(right, (ID3DXSprite *self, const D3DXMATRIX *world, const D3DXMATRIX *view))
SAID(left, (ID3DXSprite *self, const D3DXMATRIX *world, const D3DXMATRIX *view))
SAID(begin, (ID3DXSprite *self, DWORD flags))
SAID(flush, (ID3DXSprite *self))
SAID(end, (ID3DXSprite *self))
SAID(lost, (ID3DXSprite *self))
SAID(reset, (ID3DXSprite *self))
static HRESULT WINAPI sprite_draw(ID3DXSprite *self, IDirect3DTexture9 *texture, const RECT *rect, const D3DXVECTOR3 *center, const D3DXVECTOR3 *at, D3DCOLOR color)
{
	note(" %d,%d", at ? (int)at->x : 0, at ? (int)at->y : 0);
	if (rect)
		note(":%dx%d", rect->right - rect->left, rect->bottom - rect->top);
	if (center)
		note("/%d,%d", (int)center->x, (int)center->y);
	if (color != COLOR)
		note("#%x", color);
	return S_OK;
}
static ID3DXSpriteVtbl sprite_methods = {sprite_query, sprite_add, sprite_leave, sprite_device, sprite_transform, sprite_set_transform, sprite_right,
	sprite_left, sprite_begin, sprite_draw, sprite_flush, sprite_end, sprite_lost, sprite_reset};
#else
typedef ID3DX10Font font_type;
typedef ID3DX10Sprite sprite_type;
typedef ID3D10Device any_device;
#define COLOR ((D3DXCOLOR){1, 0.5f, 0.25f, 0.75f})
#define CREATE_FONT D3DX10CreateFontW

#define SAID(name, arguments) static HRESULT WINAPI sprite_##name arguments { note(" " #name); return S_OK; }
static HRESULT WINAPI sprite_query(ID3DX10Sprite *self, REFIID iid, void **out) { *out = NULL; note(" query"); return E_NOINTERFACE; }
static ULONG WINAPI sprite_add(ID3DX10Sprite *self) { note(" add"); return 2; }
static ULONG WINAPI sprite_leave(ID3DX10Sprite *self) { note(" leave"); return 1; }
SAID(begin, (ID3DX10Sprite *self, UINT flags))
SAID(flush, (ID3DX10Sprite *self))
SAID(immediate, (ID3DX10Sprite *self, sprite_piece *pieces, UINT count, UINT size, UINT flags))
SAID(end, (ID3DX10Sprite *self))
SAID(view, (ID3DX10Sprite *self, D3DXMATRIX *out))
SAID(set_view, (ID3DX10Sprite *self, D3DXMATRIX *view))
SAID(projection, (ID3DX10Sprite *self, D3DXMATRIX *out))
SAID(device, (ID3DX10Sprite *self, ID3D10Device **out))
static BOOL whole_pieces;
static HRESULT WINAPI sprite_set_projection(ID3DX10Sprite *self, D3DXMATRIX *projection)
{
	note(" set_projection");
	for (int index = 0; whole_pieces && index < 16; ++index)
		note("%c%d", index ? ',' : ' ', (int)(((float *)projection)[index] * 1000000));
	return S_OK;
}
static HRESULT WINAPI sprite_draw(ID3DX10Sprite *self, sprite_piece *pieces, UINT count)
{
	note(" (%d)", count);
	for (UINT index = 0; index < count; ++index) {
		const sprite_piece *const piece = &pieces[index];
		const D3DXMATRIX *const at = &piece->matWorld;
		note(" %d", thousandths(at->m[3][0]));
		note(",%d", thousandths(at->m[3][1]));
		note(":%d", thousandths(at->m[0][0]));
		note("x%d", thousandths(at->m[1][1]));
		if (whole_pieces) {
			for (int row = 0; row < 4; ++row)
				{
					note(" [%d", thousandths(at->m[row][0]));
					note(" %d", thousandths(at->m[row][1]));
					note(" %d", thousandths(at->m[row][2]));
					note(" %d", thousandths(at->m[row][3]));
					note("]");
				}
			note(" size %d", thousandths(piece->TexSize.x * 256));
			note(" %d", thousandths(piece->TexSize.y * 256));
			note(" color %d", thousandths(piece->ColorModulate.r));
			note(" %d", thousandths(piece->ColorModulate.g));
			note(" %d", thousandths(piece->ColorModulate.b));
			note(" %d", thousandths(piece->ColorModulate.a));
			note(" index %d", piece->TextureIndex);
		}
	}
	return S_OK;
}
static const ID3DX10SpriteVtbl sprite_methods = {sprite_query, sprite_add, sprite_leave, sprite_begin, sprite_draw, sprite_flush, sprite_immediate,
	sprite_end, sprite_view, sprite_set_view, sprite_projection, sprite_set_projection, sprite_device};
#endif

static sprite_type own_sprite = {&sprite_methods};
static any_device *device;
static made_font file;

/* Gives the font every character the texts use, so that no font of the system takes part. */
static void all_characters(void)
{
	static const WCHAR used[] = L" !\"#$%&'()*+,-./0123456789:;<=>?@ABCDE[\\]^_{|}~\x00a0\x00ad\x00b7\x00e9\x0301\x0416\x05d0\x05d1\x0627\x0e01\x200b\x200d\x2010\x2013\x2014\x2019\x2026"
		L"\x2028\x20ac\x3001\x3042\x4e00\xac00\xff21\xffff";
	/* The plain boxes: D is a letter and a mark in one, whose box Windows finds differently after some characters. */
	static const BYTE boxes[] = {2, 3, 4, 3, 6};
	enum { COUNT = ARRAYSIZE(used) - 1 };
	BYTE *entry = file.bytes + 12;
	while (font_read(entry) != 0x636d6170)
		entry += 16;
	font_begin(&file);
	const DWORD begun = file.size;
	const short start[] = {0, 1, 3, 1, 0, 12, 4, 16 + 8 * COUNT, 0, 2 * COUNT, 128, 6, 2 * COUNT - 128};
	font_words(&file, start, ARRAYSIZE(start));
	for (int at = 0; at < COUNT; ++at)
		font16(&file, used[at]);
	font16(&file, 0);
	for (int at = 0; at < COUNT; ++at)
		font16(&file, used[at]);
	for (int at = 0; at < COUNT; ++at) {
		const WCHAR letter = used[at];
		font16(&file, letter == 0xffff ? 1 : (letter == ' ' ? 1 : letter >= 'A' && letter <= 'E' ? 2 + letter - 'A' : boxes[letter % 5]) - letter);
	}
	for (int at = 0; at < COUNT; ++at)
		font16(&file, 0);
	const DWORD size = file.size - begun;
	while (file.size & 3)
		file.bytes[file.size++] = 0;
	font_place(entry + 4, font_sum(file.bytes + begun, file.size - begun));
	font_place(entry + 8, begun);
	font_place(entry + 12, size);
}
