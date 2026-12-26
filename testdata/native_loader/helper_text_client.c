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
SAID(set_projection, (ID3DX10Sprite *self, D3DXMATRIX *projection))
SAID(device, (ID3DX10Sprite *self, ID3D10Device **out))
static BOOL whole_pieces;
static HRESULT WINAPI sprite_draw(ID3DX10Sprite *self, sprite_piece *pieces, UINT count)
{
	note(" (%d)", count);
	for (UINT index = 0; index < count; ++index) {
		const sprite_piece *const piece = &pieces[index];
		const D3DXMATRIX *const at = &piece->matWorld;
		note(" %d,%d:%dx%d", thousandths(at->m[3][0]), thousandths(at->m[3][1]), thousandths(at->m[0][0]), thousandths(at->m[1][1]));
		if (whole_pieces) {
			for (int row = 0; row < 4; ++row)
				note(" [%d %d %d %d]", thousandths(at->m[row][0]), thousandths(at->m[row][1]), thousandths(at->m[row][2]), thousandths(at->m[row][3]));
			note(" size %d %d color %d %d %d %d index %d", thousandths(piece->TexSize.x * 256), thousandths(piece->TexSize.y * 256),
				thousandths(piece->ColorModulate.r), thousandths(piece->ColorModulate.g), thousandths(piece->ColorModulate.b), thousandths(piece->ColorModulate.a),
				piece->TextureIndex);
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

static void show_text(const WCHAR *text)
{
	note("\"");
	for (; *text; ++text)
		if (*text < ' ')
			note("\\%x", *text);
		else
			note("%c", (char)*text);
	note("\"");
}

static void lay_out(font_type *font, const WCHAR *text, INT count, const RECT *rect, UINT format)
{
	RECT measured = {0}, drawn = {0};
	if (rect)
		measured = drawn = *rect;
	show_text(text);
	const INT height = CALL(font, DrawTextW, NULL, text, count, rect ? &measured : NULL, format | DT_CALCRECT, COLOR);
	note(" %x: %d %d,%d,%d,%d |", format, height, measured.left, measured.top, measured.right, measured.bottom);
	const INT again = CALL(font, DrawTextW, &own_sprite, text, count, rect ? &drawn : NULL, format, COLOR);
	note(" | %d%s\n", again, rect && memcmp(&drawn, rect, sizeof drawn) ? " changed" : "");
}

static void layouts(font_type *font)
{
	static const WCHAR *const texts[] = {L"", L"A", L"AB", L"A\nA", L"A\r\nA", L"A\rA", L"A\n\rA", L"A\n", L"\n", L"\n\n", L"A\n\nB", L"AB CD E", L"A  B   C", L" AB", L"AB ",
		L"AAAAAAAAAA", L"AAAAAAAA B", L"A\tB", L"\tA", L"\t\t\tA\tA", L"A&B", L"&A", L"&&A", L"A&", L"A&&B", L"AB CD\nEEEE AA B", L"A\nB\nC\nD\nE\nA", L"A      \nB", L"AAAA    BBBB",
		L"AB CDE\r\n\r\nE A", L"      ", L"\t\t\t\t", L"E&E E\tA"};
	static const UINT formats[] = {0, DT_SINGLELINE, DT_WORDBREAK, DT_WORDBREAK | DT_SINGLELINE, DT_EXPANDTABS, DT_EXPANDTABS | DT_WORDBREAK, DT_NOPREFIX, DT_CENTER, DT_RIGHT,
		DT_CENTER | DT_WORDBREAK, DT_RIGHT | DT_WORDBREAK, DT_BOTTOM, DT_VCENTER, DT_BOTTOM | DT_SINGLELINE, DT_VCENTER | DT_SINGLELINE, DT_BOTTOM | DT_WORDBREAK, DT_NOCLIP,
		DT_NOCLIP | DT_WORDBREAK, DT_NOCLIP | DT_CENTER | DT_VCENTER, DT_CENTER | DT_RIGHT, DT_VCENTER | DT_BOTTOM};
	static const RECT rects[] = {{10, 10, 50, 50}, {-10, 5, 25, 300}, {10, 10, -30, 40}, {0, 0, 20, 15}};
	for (int text = 0; text < ARRAYSIZE(texts); ++text)
		for (int format = 0; format < ARRAYSIZE(formats); ++format) {
			lay_out(font, texts[text], -1, NULL, formats[format]);
			for (int rect = 0; rect < ARRAYSIZE(rects); ++rect)
				lay_out(font, texts[text], -1, &rects[rect], formats[format]);
		}
	static const UINT rarer[] = {DT_EXTERNALLEADING, DT_END_ELLIPSIS, DT_PATH_ELLIPSIS, DT_WORD_ELLIPSIS, DT_EDITCONTROL, DT_EDITCONTROL | DT_WORDBREAK, DT_RTLREADING, DT_HIDEPREFIX,
		DT_PREFIXONLY, DT_NOFULLWIDTHCHARBREAK, DT_MODIFYSTRING, DT_INTERNAL, DT_TABSTOP | 0x400, DT_TABSTOP | DT_EXPANDTABS | 0x400, DT_TABSTOP | DT_EXPANDTABS | 0x100 };
	static const int some[] = {1, 11, 15, 17, 20, 25, 26, 32};
	for (int text = 0; text < ARRAYSIZE(some); ++text)
		for (int format = 0; format < ARRAYSIZE(rarer); ++format)
			lay_out(font, texts[some[text]], -1, rects, rarer[format]);
	/* Counts that are not the length, and text in the narrow form. */
	static const int counts[] = {-1, 0, 1, 2, 3, 6};
	for (int count = 0; count < ARRAYSIZE(counts); ++count) {
		lay_out(font, L"AB CDE", counts[count], rects, 0);
		RECT rect = rects[0];
		const INT height = CALL(font, DrawTextA, &own_sprite, "AB CDE", counts[count], &rect, 0, COLOR);
		note(" narrow %d\n", height);
	}
	INT height = CALL(font, DrawTextW, &own_sprite, NULL, -1, NULL, 0, COLOR);
	note(" nothing %d", height);
	height = CALL(font, DrawTextA, &own_sprite, NULL, -1, NULL, 0, COLOR);
	note(" %d\n", height);
}

static void sizes(void)
{
	static const int heights[] = {-1, -5, -8, -10, -20, -40, 0, 1, 2, 6, 12, 23, 40, 72, 100, 130, 250, 258, 512, 600};
	for (int height = 0; height < ARRAYSIZE(heights); ++height)
		for (int levels = 0; levels < 4; ++levels) {
			font_type *font = NULL;
			TEXTMETRICW metrics = {0};
			RECT box = {0};
			POINT place = {0};
			const HRESULT result = CREATE_FONT(device, heights[height], 0, FW_NORMAL, levels == 3 ? 30 : levels, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
				levels == 2 ? NONANTIALIASED_QUALITY : DEFAULT_QUALITY, DEFAULT_PITCH, L"RavenHelper", &font);
			note("font %d %d: %x", heights[height], levels, result);
			if (FAILED(result)) {
				note("\n");
				continue;
			}
			CALL(font, GetTextMetricsW, &metrics);
			note(" height %d ascent %d", metrics.tmHeight, metrics.tmAscent);
			for (UINT glyph = 0; glyph < 9; ++glyph) {
#if DIRECT3D == 9
				IDirect3DTexture9 *texture = NULL;
				const HRESULT given = CALL(font, GetGlyphData, glyph, &texture, &box, &place);
				D3DSURFACE_DESC desc = {0};
				if (texture) {
					CALL(texture, GetLevelDesc, 0, &desc);
					if (glyph == 0)
						note(" %dx%d levels %d format %d pool %d usage %x", desc.Width, desc.Height, CALL(texture, GetLevelCount), desc.Format, desc.Pool, desc.Usage);
					CALL(texture, Release);
				}
#else
				ID3D10ShaderResourceView *texture = NULL;
				const HRESULT given = CALL(font, GetGlyphData, glyph, &texture, &box, &place);
				D3D10_TEXTURE2D_DESC desc = {0};
				if (texture) {
					ID3D10Texture2D *resource;
					D3D10_SHADER_RESOURCE_VIEW_DESC view;
					CALL(texture, GetResource, (ID3D10Resource **)&resource);
					CALL(texture, GetDesc, &view);
					CALL(resource, GetDesc, &desc);
					if (glyph == 0)
						note(" %dx%d levels %d of %d format %d usage %d bind %x view %d %d", desc.Width, desc.Height, desc.MipLevels, desc.ArraySize, desc.Format, desc.Usage,
							desc.BindFlags, view.ViewDimension, view.Format);
					CALL(resource, Release);
					CALL(texture, Release);
				}
#endif
				note(" [%x %d %d,%d,%d,%d %d,%d]", given, texture != NULL, box.left, box.top, box.right, box.bottom, place.x, place.y);
			}
			note(" left %d\n", CALL(font, Release));
		}
}

__declspec(dllexport) void raven_entry(void)
{
	DWORD count = 0;
#if DIRECT3D == 9
	IDirect3D9 *const direct3d = Direct3DCreate9(D3D_SDK_VERSION);
	const HWND window = CreateWindowExA(0, "STATIC", "text", WS_OVERLAPPED, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
	D3DPRESENT_PARAMETERS presented = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = window, .BackBufferWidth = 64, .BackBufferHeight = 64};
	HRESULT result = CALL(direct3d, CreateDevice, 0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &presented, &device);
	if (FAILED(result))
		result = CALL(direct3d, CreateDevice, 0, D3DDEVTYPE_NULLREF, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &presented, &device);
#else
	HRESULT (WINAPI *const create)(IDXGIAdapter *, D3D10_DRIVER_TYPE, HMODULE, UINT, D3D10_FEATURE_LEVEL1, UINT, ID3D10Device1 **) =
		(void *)GetProcAddress(LoadLibraryA("d3d10_1.dll"), "D3D10CreateDevice1");
	const HRESULT result = create(NULL, KIND, NULL, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, (ID3D10Device1 **)&device);
#endif
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	make_font(&file, L"RavenHelper", 0);
	AddFontMemResourceEx(file.bytes, file.size, NULL, &count);
	font_type *font = NULL;
	const HRESULT made = SUCCEEDED(result) ? CREATE_FONT(device, -20, 0, FW_NORMAL, 1, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"RavenHelper", &font) : E_FAIL;
	note("device %x fonts %d font %x\n", result, count, made);
	if (SUCCEEDED(made)) {
#if DIRECT3D == 10
		whole_pieces = TRUE;
		lay_out(font, L"AB", -1, NULL, 0);
		whole_pieces = FALSE;
#endif
		layouts(font);
		sizes();
	}
	measured_end();
}
