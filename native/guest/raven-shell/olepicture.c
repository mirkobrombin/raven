/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the pictures a document keeps of the objects in it: how they are copied, measured, drawn and stored. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "classes.h"
#include "oleobject.h"

HRESULT raven_read(IStream *stream, void *to, ULONG size)
{
	ULONG done = 0;
	const HRESULT result = IStream_Read(stream, to, size, &done);
	return FAILED(result) ? result : done == size ? S_OK : STG_E_READFAULT;
}

HRESULT raven_write(IStream *stream, const void *from, ULONG size)
{
	return size ? IStream_Write(stream, from, size, NULL) : S_OK;
}

HRESULT raven_copy_medium(const FORMATETC *format, const STGMEDIUM *from, STGMEDIUM *to)
{
	ZeroMemory(to, sizeof *to);
	switch (from->tymed) {
	case TYMED_NULL:
		return S_OK;
	case TYMED_ISTREAM:
	case TYMED_ISTORAGE:
		to->pstm = from->pstm;
		if (to->pstm)
			IUnknown_AddRef((IUnknown *)to->pstm);
		break;
	case TYMED_FILE: {
		const HRESULT result = raven_task_text(from->lpszFileName, &to->lpszFileName);
		if (FAILED(result))
			return result;
		break;
	}
	default:
		to->hGlobal = OleDuplicateData(from->hGlobal, format->cfFormat, GMEM_MOVEABLE);
		if (!to->hGlobal)
			return E_OUTOFMEMORY;
	}
	to->tymed = from->tymed;
	return S_OK;
}

DWORD raven_picture_medium(CLIPFORMAT format)
{
	switch (format) {
	case CF_METAFILEPICT:
		return TYMED_MFPICT;
	case CF_ENHMETAFILE:
		return TYMED_ENHMF;
	case CF_DIB:
		return TYMED_HGLOBAL;
	case CF_BITMAP:
		return TYMED_GDI;
	default:
		return TYMED_NULL;
	}
}

/* --- Bitmaps. --- */

static ULONG colours_of(const BITMAPINFOHEADER *header)
{
	const ULONG masks = header->biSize == sizeof *header && header->biCompression == BI_BITFIELDS ? 3 : 0;
	if (header->biClrUsed && header->biClrUsed <= 256)
		return header->biClrUsed + masks;
	return header->biBitCount && header->biBitCount <= 8 ? 1u << header->biBitCount : masks;
}

static const void *bits_of(const BITMAPINFOHEADER *header)
{
	return (const BYTE *)header + header->biSize + colours_of(header) * sizeof(RGBQUAD);
}

HGLOBAL raven_dib_of(HBITMAP bitmap)
{
	BITMAP shape;
	if (!GetObjectW(bitmap, sizeof shape, &shape))
		return NULL;
	const ULONG size = (ULONG)shape.bmWidth * 4 * (ULONG)shape.bmHeight;
	HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(BITMAPINFOHEADER) + size);
	BITMAPINFOHEADER *header = memory ? GlobalLock(memory) : NULL;
	if (!header)
		return NULL;
	header->biSize = sizeof *header;
	header->biWidth = shape.bmWidth;
	header->biHeight = shape.bmHeight;
	header->biPlanes = 1;
	header->biBitCount = 32;
	header->biSizeImage = size;
	HDC dc = GetDC(NULL);
	const int rows = GetDIBits(dc, bitmap, 0, (UINT)shape.bmHeight, header + 1, (BITMAPINFO *)header, DIB_RGB_COLORS);
	ReleaseDC(NULL, dc);
	GlobalUnlock(memory);
	if (rows)
		return memory;
	GlobalFree(memory);
	return NULL;
}

/* --- Size. --- */

static LONG in_himetric(LONG pixels, LONG per_metre, int per_inch)
{
	return per_metre > 0 ? MulDiv(pixels, 100000, per_metre) : MulDiv(pixels, 2540, per_inch);
}

BOOL raven_picture_extent(CLIPFORMAT format, const STGMEDIUM *medium, SIZEL *out)
{
	ENHMETAHEADER enhanced;
	BITMAP shape;
	HDC dc = GetDC(NULL);
	const int across = GetDeviceCaps(dc, LOGPIXELSX), down = GetDeviceCaps(dc, LOGPIXELSY);
	ReleaseDC(NULL, dc);
	if (!medium->hGlobal)
		return FALSE;
	if (format == CF_ENHMETAFILE) {
		if (!GetEnhMetaFileHeader(medium->hEnhMetaFile, sizeof enhanced, &enhanced))
			return FALSE;
		out->cx = enhanced.rclFrame.right - enhanced.rclFrame.left;
		out->cy = enhanced.rclFrame.bottom - enhanced.rclFrame.top;
		return TRUE;
	}
	if (format == CF_BITMAP) {
		if (!GetObjectW(medium->hBitmap, sizeof shape, &shape))
			return FALSE;
		out->cx = in_himetric(shape.bmWidth, 0, across);
		out->cy = in_himetric(shape.bmHeight, 0, down);
		return TRUE;
	}
	const void *data = format == CF_DIB || format == CF_METAFILEPICT ? GlobalLock(medium->hGlobal) : NULL;
	if (!data)
		return FALSE;
	if (format == CF_DIB) {
		const BITMAPINFOHEADER *header = data;
		out->cx = in_himetric(header->biWidth, header->biXPelsPerMeter, across);
		out->cy = in_himetric(header->biHeight < 0 ? -header->biHeight : header->biHeight, header->biYPelsPerMeter, down);
	} else {
		const METAFILEPICT *picture = data;
		out->cx = picture->xExt < 0 ? -picture->xExt : picture->xExt;
		out->cy = picture->yExt < 0 ? -picture->yExt : picture->yExt;
	}
	GlobalUnlock(medium->hGlobal);
	return TRUE;
}

/* --- Drawing. --- */

/* A metafile draws in units of its own, which the bounds are divided into. */
static HRESULT draw_metafile(HGLOBAL memory, HDC dc, const RECTL *bounds)
{
	POINT corners[2] = {{bounds->left, bounds->top}, {bounds->right, bounds->bottom}};
	const METAFILEPICT *picture = GlobalLock(memory);
	if (!picture)
		return OLE_E_BLANK;
	const int saved = SaveDC(dc);
	LPtoDP(dc, corners, 2);
	SetMapMode(dc, MM_ANISOTROPIC);
	SetViewportOrgEx(dc, corners[0].x, corners[0].y, NULL);
	SetViewportExtEx(dc, corners[1].x - corners[0].x, corners[1].y - corners[0].y, NULL);
	const BOOL played = PlayMetaFile(dc, picture->hMF);
	RestoreDC(dc, saved);
	GlobalUnlock(memory);
	return played ? S_OK : E_FAIL;
}
