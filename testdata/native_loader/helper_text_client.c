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
	note(" | %d", again);
	note("%s", rect && memcmp(&drawn, rect, sizeof drawn) ? " changed" : "");
	note("\n");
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
	static const int heights[] = {-1, -5, -8, -10, -20, -40, 0, 1, 2, 6, 12, 23, 40, 72, 100, 130, 250, 258};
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
						{
							note(" %d", desc.Width);
							note("x%d", desc.Height);
							note(" levels %d", CALL(texture, GetLevelCount));
							note(" format %d", desc.Format);
							note(" pool %d", desc.Pool);
							note(" usage %x", desc.Usage);
						}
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

/* Where a line may end: the width leaves room for four letters. */
static void breaks(font_type *font)
{
	static const WCHAR between[] = L".,;:!?-_/\\'\"()[]{}<>+*=%$#@|~^1\x00a0\x00ad\x00b7\x00e9\x0416\x05d0\x0627\x0e01\x2010\x2013\x2014\x2019\x2026\x200b\x20ac\x3001\x3042\x4e00\xac00\xff21";
	static const RECT rect = {0, 0, 40, 500};
	for (int index = 0; between[index]; ++index) {
		const WCHAR texts[][8] = {{'A', 'A', between[index], 'A', 'A', 'A', 0}, {'A', 'A', between[index], between[index], 'A', 'A', 0},
			{'A', ' ', between[index], 'A', 'A', 'A', 0}, {'A', 'A', between[index], ' ', 'A', 'A', 0}};
		note("between %x:", between[index]);
		for (int text = 0; text < ARRAYSIZE(texts); ++text) {
			RECT drawn = rect;
			const INT height = CALL(font, DrawTextW, &own_sprite, texts[text], -1, &drawn, DT_WORDBREAK, COLOR);
			note(" = %d\n", height);
		}
	}
	static const WCHAR *const texts[] = {L"A12AAA", L"A1.2AAA", L"AAA12", L"12AAAA", L"1.2.3.4.5", L"1,234,567", L"AA..AAA", L"\x4e00\x4e00\x4e00\x4e00\x4e00\x4e00", L"AB\x05d0\x05d1 AB",
		L"\x05d0\x05d1", L"AB \x05d0\x05d1 CD", L"A\xd83d\xde00" L"B", L"A\x0301" L"B", L"A\x0001" L"B", L"A\x007f" L"B", L"A\x200d" L"B", L"A\x2028" L"B", L"A\x000b" L"B", L"A\x000c" L"B"};
	static const UINT formats[] = {0, DT_WORDBREAK, DT_WORDBREAK | DT_RTLREADING, DT_RTLREADING | DT_CENTER, DT_RTLREADING | DT_RIGHT, DT_SINGLELINE | DT_WORDBREAK};
	for (int text = 0; text < ARRAYSIZE(texts); ++text)
		for (int format = 0; format < ARRAYSIZE(formats); ++format) {
			RECT drawn = rect;
			note("shaped %d %x:", text, formats[format]);
			const INT height = CALL(font, DrawTextW, &own_sprite, texts[text], -1, &drawn, formats[format], COLOR);
			note(" = %d\n", height);
		}
}

#if DIRECT3D == 10
/* What a font draws by itself, on a canvas of the device. */
static void on_canvas(font_type *font)
{
	enum { WIDE = 48, HIGH = 24 };
	D3D10_TEXTURE2D_DESC desc = {WIDE, HIGH, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D10_USAGE_DEFAULT, D3D10_BIND_RENDER_TARGET, 0, 0};
	static const float back[] = {0.2f, 0.4f, 0.6f, 0.8f};
	const D3D10_VIEWPORT port = {0, 0, WIDE, HIGH, 0, 1}, part = {8, 4, 32, 16, 0, 1};
	const RECT rects[] = {{0, 0, WIDE, HIGH}, {2, 1, 14, 12}};
	ID3D10Texture2D *canvas, *copy;
	ID3D10RenderTargetView *target;
	CALL(device, CreateTexture2D, &desc, NULL, &canvas);
	desc.Usage = D3D10_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
	CALL(device, CreateTexture2D, &desc, NULL, &copy);
	CALL(device, CreateRenderTargetView, (ID3D10Resource *)canvas, NULL, &target);
	for (int which = 0; which < 5; ++which) {
		ID3DX10Sprite *sprite = NULL;
		ID3D10BlendState *blend = NULL;
		ID3D10DepthStencilState *depth = NULL;
		ID3D10VertexShader *shader = NULL;
		D3D10_PRIMITIVE_TOPOLOGY topology;
		float factor[4];
		UINT mask, reference;
		D3D10_MAPPED_TEXTURE2D mapped;
		CALL(device, ClearState);
		CALL(device, OMSetRenderTargets, 1, &target, NULL);
		CALL(device, RSSetViewports, 1, which == 2 ? &part : &port);
		CALL(device, IASetPrimitiveTopology, D3D10_PRIMITIVE_TOPOLOGY_LINELIST);
		CALL(device, ClearRenderTargetView, target, back);
		if (which >= 3) {
			D3DX10CreateSprite(device, 0, &sprite);
			CALL(sprite, Begin, which == 3 ? 0 : SPRITE_SAVE_STATE);
		}
		whole_pieces = TRUE;
		note("canvas %d projection", which);
		RECT rect = rects[which == 1];
		CALL(font, DrawTextW, &own_sprite, L"", -1, &rect, 0, COLOR);
		whole_pieces = FALSE;
		const INT height = CALL(font, DrawTextW, sprite, L"AB C", -1, &rect, 0, COLOR);
		note(" height %d", height);
		if (sprite) {
			const HRESULT ended = CALL(sprite, End);
			note(" end %x", ended);
			D3DXMATRIX matrix;
			CALL(sprite, GetProjectionTransform, &matrix);
			note(" projection %d", thousandths(matrix.m[0][0]));
			note(" %d", thousandths(matrix.m[3][0]));
		}
		CALL(device, OMGetBlendState, &blend, factor, &mask);
		CALL(device, OMGetDepthStencilState, &depth, &reference);
		CALL(device, VSGetShader, &shader);
		CALL(device, IAGetPrimitiveTopology, &topology);
		note(" blend %d depth %d shader %d topology %d\n", blend != NULL, depth != NULL, shader != NULL, topology);
		/* A device doesn't hold what is set on it, so the sprite goes last. */
		if (sprite)
			CALL(sprite, Release);
		if (blend)
			CALL(blend, Release);
		if (depth)
			CALL(depth, Release);
		if (shader)
			CALL(shader, Release);
		CALL(device, CopyResource, (ID3D10Resource *)copy, (ID3D10Resource *)canvas);
		if (FAILED(CALL(copy, Map, 0, D3D10_MAP_READ, 0, &mapped)))
			continue;
		for (UINT y = 0; y < HIGH; ++y) {
			note("%d:", y);
			for (UINT x = 0; x < WIDE; ++x) {
				const DWORD color = ((const DWORD *)((const BYTE *)mapped.pData + y * mapped.RowPitch))[x];
				if (color == 0xcc996633)
					note(".");
				else
					note(" %x", color);
			}
			note("\n");
		}
		CALL(copy, Unmap, 0);
	}
}
#endif

/* Glyphs that the font doesn't have, and texts and characters made ready before they are drawn. */
static void ready(font_type *font)
{
	static const UINT glyphs[] = {8, 9, 10, 100, 0xffff, 0x10000};
	RECT box;
	POINT place;
	for (int index = 0; index < ARRAYSIZE(glyphs); ++index) {
		HRESULT result = CALL(font, GetGlyphData, glyphs[index], NULL, NULL, NULL);
		note("glyph %x: %x", glyphs[index], result);
		SetRect(&box, 5, 5, 5, 5);
		place.x = place.y = 5;
		result = CALL(font, GetGlyphData, glyphs[index], NULL, &box, &place);
		note(" %x %d,%d,%d,%d %d,%d\n", result, box.left, box.top, box.right, box.bottom, place.x, place.y);
	}
	HRESULT result = CALL(font, PreloadCharacters, 'A', 'E');
	note("ready %x", result);
	result = CALL(font, PreloadCharacters, 'E', 'A');
	note(" %x", result);
	result = CALL(font, PreloadGlyphs, 0, 5);
	note(" %x", result);
	result = CALL(font, PreloadGlyphs, 5, 0);
	note(" %x", result);
	result = CALL(font, PreloadGlyphs, 5, 200);
	note(" %x", result);
	result = CALL(font, PreloadTextW, L"AB", -1);
	note(" %x", result);
	result = CALL(font, PreloadTextW, L"AB", 0);
	note(" %x", result);
	result = CALL(font, PreloadTextW, NULL, -1);
	note(" %x", result);
	result = CALL(font, PreloadTextW, NULL, 0);
	note(" %x", result);
	result = CALL(font, PreloadTextA, "AB", 1);
	note(" %x", result);
	result = CALL(font, PreloadTextA, NULL, 0);
	note(" %x", result);
	result = CALL(font, PreloadTextA, NULL, -1);
	note(" %x\n", result);
	result = CALL(font, GetDevice, NULL);
	note("asked %x", result);
	result = CALL(font, GetDescA, NULL);
	note(" %x", result);
	result = CALL(font, GetDescW, NULL);
	note(" %x", result);
	const HDC context = CALL(font, GetDC);
	note(" align %x", GetTextAlign(context));
	note(" mode %d", GetBkMode(context));
	note(" map %d", GetMapMode(context));
	note("\n");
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
	/* The box of all letters begins where they are drawn from: Windows cuts what is wider than that box. */
	for (DWORD table = 0; table < file.tables; ++table)
		if (font_read(file.bytes + 12 + table * 16) == 0x68656164)
			file.bytes[font_read(file.bytes + 20 + table * 16) + 37] = 0;
	all_characters();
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
		breaks(font);
#if DIRECT3D == 10
		on_canvas(font);
#endif
		ready(font);
	}
	measured_end();
}
