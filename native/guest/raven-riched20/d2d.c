/* SPDX-License-Identifier: MIT */
// Drawing a document on a Direct2D render target, which hosts without a device context ask for through ITextServices2::TxDrawD2D.
// Text is laid out and measured with GDI as everywhere else; each piece becomes a DirectWrite glyph run of the font GDI measured it
// with, advanced by GDI's widths, so it lands where the layout put it.
#include "re.h"
#include <d2d1.h>
#include <dwrite.h>

static const GUID iid_dwrite_factory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

typedef struct
{
	re_canvas base;
	ID2D1RenderTarget *target;
	IDWriteGdiInterop *interop;
} d2d_canvas;

static IDWriteGdiInterop *gdi_interop(void)
{
	static IDWriteGdiInterop *shared;
	if (shared)
		return shared;
	HMODULE library = LoadLibraryW(L"dwrite.dll");
	HRESULT (WINAPI *create)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **) = library ? (void *)GetProcAddress(library, "DWriteCreateFactory") : NULL;
	IDWriteFactory *factory = NULL;
	IDWriteGdiInterop *made = NULL;
	if (!create || FAILED(create(DWRITE_FACTORY_TYPE_SHARED, &iid_dwrite_factory, (IUnknown **)&factory)))
		return NULL;
	if (SUCCEEDED(IDWriteFactory_GetGdiInterop(factory, &made)) && InterlockedCompareExchangePointer((void **)&shared, made, NULL))
		IDWriteGdiInterop_Release(made);
	IDWriteFactory_Release(factory);
	return shared;
}

static ID2D1Brush *brush_of(d2d_canvas *self, COLORREF color)
{
	D2D1_COLOR_F value = {GetRValue(color) / 255.0f, GetGValue(color) / 255.0f, GetBValue(color) / 255.0f, 1.0f};
	ID2D1SolidColorBrush *brush = NULL;
	if (FAILED(ID2D1RenderTarget_CreateSolidColorBrush(self->target, &value, NULL, &brush)))
		return NULL;
	return (ID2D1Brush *)brush;
}

static void d2d_fill(re_canvas *canvas, const RECT *area, COLORREF color)
{
	d2d_canvas *self = (d2d_canvas *)canvas;
	ID2D1Brush *brush = brush_of(self, color);
	if (!brush)
		return;
	D2D1_RECT_F rect = {(FLOAT)area->left, (FLOAT)area->top, (FLOAT)area->right, (FLOAT)area->bottom};
	ID2D1RenderTarget_FillRectangle(self->target, &rect, brush);
	ID2D1Brush_Release(brush);
}

// One glyph for each character, two halves of a surrogate pair making one; its advance is the width GDI gave the characters it stands for.
static void d2d_text(re_canvas *canvas, INT x, INT top, const WCHAR *text, INT count, COLORREF fore, COLORREF back, BOOL opaque)
{
	d2d_canvas *self = (d2d_canvas *)canvas;
	TEXTMETRICW metrics;
	SIZE size;
	INT *ends = re_alloc(count * sizeof(INT));
	UINT32 *points = re_alloc(count * sizeof(UINT32));
	UINT16 *glyphs = re_alloc(count * sizeof(UINT16));
	FLOAT *advances = re_alloc(count * sizeof(FLOAT));
	DWRITE_GLYPH_OFFSET *offsets = re_calloc(count * sizeof(DWRITE_GLYPH_OFFSET));
	IDWriteFontFace *face = NULL;
	ID2D1Brush *brush = NULL;
	if (!ends || !points || !glyphs || !advances || !offsets || !GetTextMetricsW(canvas->dc, &metrics) ||
		!GetTextExtentExPointW(canvas->dc, text, count, 0, NULL, ends, &size))
		goto done;
	if (opaque) {
		RECT cell = {x, top, x + size.cx, top + metrics.tmHeight};
		d2d_fill(canvas, &cell, back);
	}
	UINT32 made = 0;
	for (INT i = 0, previous = 0; i < count; i++) {
		BOOL pair = IS_HIGH_SURROGATE(text[i]) && i + 1 < count && IS_LOW_SURROGATE(text[i + 1]);
		points[made] = pair ? 0x10000 + ((text[i] - 0xd800) << 10) + (text[i + 1] - 0xdc00) : text[i];
		if (pair)
			i++;
		advances[made++] = (FLOAT)(ends[i] - previous);
		previous = ends[i];
	}
	if (!self->interop || FAILED(IDWriteGdiInterop_CreateFontFaceFromHdc(self->interop, canvas->dc, &face)) ||
		FAILED(IDWriteFontFace_GetGlyphIndices(face, points, made, glyphs)) || !(brush = brush_of(self, fore)))
		goto done;
	DWRITE_GLYPH_RUN run = {face, (FLOAT)(metrics.tmHeight - metrics.tmInternalLeading), made, glyphs, advances, offsets, FALSE, 0};
	D2D1_POINT_2F origin = {(FLOAT)x, (FLOAT)(top + metrics.tmAscent)};
	ID2D1RenderTarget_DrawGlyphRun(self->target, origin, &run, brush, DWRITE_MEASURING_MODE_GDI_CLASSIC);
done:
	if (brush)
		ID2D1Brush_Release(brush);
	if (face)
		IDWriteFontFace_Release(face);
	re_free(ends);
	re_free(points);
	re_free(glyphs);
	re_free(advances);
	re_free(offsets);
}

static void d2d_clip(re_canvas *canvas, const RECT *area)
{
	D2D1_RECT_F rect = {(FLOAT)area->left, (FLOAT)area->top, (FLOAT)area->right, (FLOAT)area->bottom};
	ID2D1RenderTarget_PushAxisAlignedClip(((d2d_canvas *)canvas)->target, &rect, D2D1_ANTIALIAS_MODE_ALIASED);
}

static void d2d_unclip(re_canvas *canvas)
{
	ID2D1RenderTarget_PopAxisAlignedClip(((d2d_canvas *)canvas)->target);
}

HRESULT re_paint_d2d(re_editor *editor, void *target, const RECT *update)
{
	d2d_canvas canvas = {{CreateCompatibleDC(NULL), FALSE, d2d_fill, d2d_text, d2d_clip, d2d_unclip, 0}, target, gdi_interop()};
	if (!canvas.base.dc)
		return E_OUTOFMEMORY;
	re_paint_canvas(editor, &canvas.base, update);
	DeleteDC(canvas.base.dc);
	return S_OK;
}
