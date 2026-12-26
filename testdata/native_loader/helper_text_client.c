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
