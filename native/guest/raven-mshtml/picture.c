/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the pictures of a page, each read once from its address and kept with the page. */
#include "page.h"

static HBITMAP read_bitmap(BYTE *bytes, DWORD size, SIZE *extent, BOOL *has_alpha)
{
	IWICImagingFactory *factory = NULL;
	IWICStream *stream = NULL;
	IWICBitmapDecoder *decoder = NULL;
	IWICBitmapFrameDecode *frame = NULL;
	IWICFormatConverter *converter = NULL;
	BITMAPINFO info = {{sizeof info.bmiHeader, 0, 0, 1, 32, BI_RGB}};
	UINT width = 0, height = 0;
	BYTE *bits = NULL;
	HBITMAP made = NULL;
	if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&factory)) &&
		SUCCEEDED(IWICImagingFactory_CreateStream(factory, &stream)) && SUCCEEDED(IWICStream_InitializeFromMemory(stream, bytes, size)) &&
		SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(factory, (IStream *)stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder)) &&
		SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame)) && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(factory, &converter)) &&
		SUCCEEDED(IWICFormatConverter_Initialize(converter, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, NULL, 0,
			WICBitmapPaletteTypeCustom)) &&
		SUCCEEDED(IWICFormatConverter_GetSize(converter, &width, &height)) && width && height && width < 0x8000 && height < 0x8000) {
		info.bmiHeader.biWidth = (LONG)width;
		info.bmiHeader.biHeight = -(LONG)height;
		made = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
		if (made && FAILED(IWICFormatConverter_CopyPixels(converter, NULL, width * 4, width * height * 4, bits))) {
			DeleteObject(made);
			made = NULL;
		}
	}
	if (made) {
		UINT index;
		extent->cx = (LONG)width;
		extent->cy = (LONG)height;
		for (index = 0; index < width * height && !*has_alpha; ++index)
			*has_alpha = bits[index * 4 + 3] != 0xff;
	}
	if (converter)
		IWICFormatConverter_Release(converter);
	if (frame)
		IWICBitmapFrameDecode_Release(frame);
	if (decoder)
		IWICBitmapDecoder_Release(decoder);
	if (stream)
		IWICStream_Release(stream);
	if (factory)
		IWICImagingFactory_Release(factory);
	return made;
}

picture *find_picture(document *page, const WCHAR *address)
{
	picture *one;
	DWORD size = 0;
	BYTE *bytes;
	for (one = page->pictures; one; one = one->next)
		if (!lstrcmpW(one->address, address))
			return one;
	if (!(one = allocate(sizeof *one)))
		return NULL;
	one->address = copy_text(address);
	if ((bytes = fetch(address, &size, NULL)) && size)
		one->bitmap = read_bitmap(bytes, size, &one->size, &one->has_alpha);
	release_memory(bytes);
	one->failed = !one->bitmap;
	one->next = page->pictures;
	return page->pictures = one;
}

void draw_picture(const picture *one, HDC dc, const RECT *box)
{
	const BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
	const HDC from = one->bitmap ? CreateCompatibleDC(dc) : NULL;
	HGDIOBJ old;
	if (!from)
		return;
	old = SelectObject(from, one->bitmap);
	if (one->has_alpha) {
		GdiAlphaBlend(dc, box->left, box->top, box->right - box->left, box->bottom - box->top, from, 0, 0, one->size.cx, one->size.cy, blend);
	} else {
		const int mode = SetStretchBltMode(dc, HALFTONE);
		SetBrushOrgEx(dc, 0, 0, NULL);
		StretchBlt(dc, box->left, box->top, box->right - box->left, box->bottom - box->top, from, 0, 0, one->size.cx, one->size.cy, SRCCOPY);
		SetStretchBltMode(dc, mode);
	}
	SelectObject(from, old);
	DeleteDC(from);
}

void close_pictures(document *page)
{
	while (page->pictures) {
		picture *const one = page->pictures;
		page->pictures = one->next;
		if (one->bitmap)
			DeleteObject(one->bitmap);
		release_memory(one->address);
		release_memory(one);
	}
}
