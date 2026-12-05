/* SPDX-License-Identifier: MIT */
// Drawing a document on a Direct2D render target, which hosts without a device context ask for through ITextServices2::TxDrawD2D.
// Text is laid out and measured with GDI as everywhere else.
#include "re.h"
#include <d2d1.h>
#include <dwrite.h>

typedef struct
{
	re_canvas base;
	ID2D1RenderTarget *target;
} d2d_canvas;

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

static void d2d_text(re_canvas *canvas, INT x, INT top, const WCHAR *text, INT count, COLORREF fore, COLORREF back, BOOL opaque)
{
	TEXTMETRICW metrics;
	SIZE size;
	(void)fore;
	if (opaque && GetTextMetricsW(canvas->dc, &metrics) && GetTextExtentPoint32W(canvas->dc, text, count, &size)) {
		RECT cell = {x, top, x + size.cx, top + metrics.tmHeight};
		d2d_fill(canvas, &cell, back);
	}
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
	d2d_canvas canvas = {{CreateCompatibleDC(NULL), FALSE, d2d_fill, d2d_text, d2d_clip, d2d_unclip, 0}, target};
	if (!canvas.base.dc)
		return E_OUTOFMEMORY;
	re_paint_canvas(editor, &canvas.base, update);
	DeleteDC(canvas.base.dc);
	return S_OK;
}
