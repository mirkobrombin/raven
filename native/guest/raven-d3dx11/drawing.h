/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What only the helper library of Direct3D 10 has: sprites, fonts, effects and devices. */
#pragma once

#include <d3dx9math.h>

#include "interface.h"

#include <d3d10effect.h>

enum {
	SPRITE_SORT_TEXTURE = 1, SPRITE_BACK_TO_FRONT = 2, SPRITE_FRONT_TO_BACK = 4, SPRITE_SAVE_STATE = 8, SPRITE_ADDREF_TEXTURES = 16
};

typedef struct {
	D3DXMATRIX matWorld;
	D3DXVECTOR2 TexCoord, TexSize;
	D3DXCOLOR ColorModulate;
	ID3D10ShaderResourceView *pTexture;
	UINT TextureIndex;
} sprite_piece;

typedef struct ID3DX10Sprite ID3DX10Sprite;
typedef struct {
	HRESULT (WINAPI *QueryInterface)(ID3DX10Sprite *self, REFIID iid, void **out);
	ULONG (WINAPI *AddRef)(ID3DX10Sprite *self);
	ULONG (WINAPI *Release)(ID3DX10Sprite *self);
	HRESULT (WINAPI *Begin)(ID3DX10Sprite *self, UINT flags);
	HRESULT (WINAPI *DrawSpritesBuffered)(ID3DX10Sprite *self, sprite_piece *pieces, UINT count);
	HRESULT (WINAPI *Flush)(ID3DX10Sprite *self);
	HRESULT (WINAPI *DrawSpritesImmediate)(ID3DX10Sprite *self, sprite_piece *pieces, UINT count, UINT size, UINT flags);
	HRESULT (WINAPI *End)(ID3DX10Sprite *self);
	HRESULT (WINAPI *GetViewTransform)(ID3DX10Sprite *self, D3DXMATRIX *out);
	HRESULT (WINAPI *SetViewTransform)(ID3DX10Sprite *self, D3DXMATRIX *view);
	HRESULT (WINAPI *GetProjectionTransform)(ID3DX10Sprite *self, D3DXMATRIX *out);
	HRESULT (WINAPI *SetProjectionTransform)(ID3DX10Sprite *self, D3DXMATRIX *projection);
	HRESULT (WINAPI *GetDevice)(ID3DX10Sprite *self, ID3D10Device **out);
} ID3DX10SpriteVtbl;
struct ID3DX10Sprite { const ID3DX10SpriteVtbl *lpVtbl; };

#define FONT_DESC(name, letter) \
	typedef struct { \
		INT Height; \
		UINT Width, Weight, MipLevels; \
		BOOL Italic; \
		BYTE CharSet, OutputPrecision, Quality, PitchAndFamily; \
		letter FaceName[LF_FACESIZE]; \
	} name;
FONT_DESC(font_desc_a, char)
FONT_DESC(font_desc_w, WCHAR)

typedef struct ID3DX10Font ID3DX10Font;
typedef struct {
	HRESULT (WINAPI *QueryInterface)(ID3DX10Font *self, REFIID iid, void **out);
	ULONG (WINAPI *AddRef)(ID3DX10Font *self);
	ULONG (WINAPI *Release)(ID3DX10Font *self);
	HRESULT (WINAPI *GetDevice)(ID3DX10Font *self, ID3D10Device **out);
	HRESULT (WINAPI *GetDescA)(ID3DX10Font *self, font_desc_a *out);
	HRESULT (WINAPI *GetDescW)(ID3DX10Font *self, font_desc_w *out);
	BOOL (WINAPI *GetTextMetricsA)(ID3DX10Font *self, TEXTMETRICA *out);
	BOOL (WINAPI *GetTextMetricsW)(ID3DX10Font *self, TEXTMETRICW *out);
	HDC (WINAPI *GetDC)(ID3DX10Font *self);
	HRESULT (WINAPI *GetGlyphData)(ID3DX10Font *self, UINT index, ID3D10ShaderResourceView **texture, RECT *box, POINT *place);
	HRESULT (WINAPI *PreloadCharacters)(ID3DX10Font *self, UINT first, UINT last);
	HRESULT (WINAPI *PreloadGlyphs)(ID3DX10Font *self, UINT first, UINT last);
	HRESULT (WINAPI *PreloadTextA)(ID3DX10Font *self, const char *text, INT count);
	HRESULT (WINAPI *PreloadTextW)(ID3DX10Font *self, const WCHAR *text, INT count);
	INT (WINAPI *DrawTextA)(ID3DX10Font *self, ID3DX10Sprite *sprite, const char *text, INT count, RECT *rect, UINT format, D3DXCOLOR color);
	INT (WINAPI *DrawTextW)(ID3DX10Font *self, ID3DX10Sprite *sprite, const WCHAR *text, INT count, RECT *rect, UINT format, D3DXCOLOR color);
} ID3DX10FontVtbl;
struct ID3DX10Font { const ID3DX10FontVtbl *lpVtbl; };

DEFINE_GUID(IID_ID3DX10Font, 0xd79dbb70, 0x5f21, 0x4d36, 0xbb, 0xc2, 0xff, 0x52, 0x5c, 0x21, 0x3c, 0xdc);
DEFINE_GUID(IID_ID3DX10Sprite, 0xba0b762d, 0x8d28, 0x43ec, 0xb9, 0xdc, 0x2f, 0x84, 0x44, 0x3b, 0x06, 0x14);

HRESULT WINAPI D3DX10CreateSprite(ID3D10Device *device, UINT size, ID3DX10Sprite **out);
HRESULT WINAPI D3DX10CreateFontIndirectA(ID3D10Device *device, const font_desc_a *desc, ID3DX10Font **out);
HRESULT WINAPI D3DX10CreateFontIndirectW(ID3D10Device *device, const font_desc_w *desc, ID3DX10Font **out);
HRESULT WINAPI D3DX10CreateFontA(ID3D10Device *device, INT height, UINT width, UINT weight, UINT levels, BOOL italic, UINT charset, UINT precision,
	UINT quality, UINT pitch, const char *face, ID3DX10Font **out);
HRESULT WINAPI D3DX10CreateFontW(ID3D10Device *device, INT height, UINT width, UINT weight, UINT levels, BOOL italic, UINT charset, UINT precision,
	UINT quality, UINT pitch, const WCHAR *face, ID3DX10Font **out);

HRESULT WINAPI D3DX10UnsetAllDeviceObjects(ID3D10Device *device);
HRESULT WINAPI D3DX10GetFeatureLevel1(ID3D10Device *device, ID3D10Device1 **out);
HRESULT WINAPI D3DX10CreateDevice(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, ID3D10Device **out);
HRESULT WINAPI D3DX10CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, DXGI_SWAP_CHAIN_DESC *desc,
	IDXGISwapChain **chain, ID3D10Device **out);

/* An effect, and a pool that effects share, from each place. */
#define EFFECT_ARGUMENTS const shader_macro *defines, ID3DInclude *include, const char *profile, UINT flags, UINT effect_flags, ID3D10Device *device
#define EFFECT_ENDS ID3D10Blob **errors, HRESULT *result
#define EFFECT_FROM_PLACES(kind, middle) \
	HRESULT WINAPI D3DX10Create##kind##FromFileA(const char *path, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS); \
	HRESULT WINAPI D3DX10Create##kind##FromFileW(const WCHAR *path, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS); \
	HRESULT WINAPI D3DX10Create##kind##FromMemory(const void *data, SIZE_T size, const char *name, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS); \
	HRESULT WINAPI D3DX10Create##kind##FromResourceA(HMODULE module, const char *resource, const char *name, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS); \
	HRESULT WINAPI D3DX10Create##kind##FromResourceW(HMODULE module, const WCHAR *resource, const WCHAR *name, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS);
EFFECT_FROM_PLACES(Effect, (ID3D10EffectPool *pool, thread_pump *pump, ID3D10Effect **effect))
EFFECT_FROM_PLACES(EffectPool, (thread_pump *pump, ID3D10EffectPool **pool))
HRESULT WINAPI D3DX10CreateAsyncEffectCreateProcessor(const char *name, EFFECT_ARGUMENTS, ID3D10EffectPool *pool, ID3D10Blob **errors, data_processor **out);
HRESULT WINAPI D3DX10CreateAsyncEffectPoolCreateProcessor(const char *name, EFFECT_ARGUMENTS, ID3D10Blob **errors, data_processor **out);
