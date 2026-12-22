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

HRESULT raven_draw_picture(CLIPFORMAT format, const STGMEDIUM *medium, HDC dc, const RECTL *bounds)
{
	const int width = bounds->right - bounds->left, height = bounds->bottom - bounds->top;
	const RECT rect = {bounds->left, bounds->top, bounds->right, bounds->bottom};
	BITMAP shape;
	BOOL drawn = FALSE;
	if (!medium->hGlobal)
		return OLE_E_BLANK;
	if (format == CF_METAFILEPICT)
		return draw_metafile(medium->hGlobal, dc, bounds);
	if (format == CF_ENHMETAFILE) {
		drawn = PlayEnhMetaFile(dc, medium->hEnhMetaFile, &rect);
	} else if (format == CF_DIB) {
		const BITMAPINFOHEADER *header = GlobalLock(medium->hGlobal);
		if (!header)
			return OLE_E_BLANK;
		drawn = StretchDIBits(dc, bounds->left, bounds->top, width, height, 0, 0, header->biWidth, header->biHeight < 0 ? -header->biHeight : header->biHeight,
			bits_of(header), (const BITMAPINFO *)header, DIB_RGB_COLORS, SRCCOPY) != 0;
		GlobalUnlock(medium->hGlobal);
	} else if (format == CF_BITMAP && GetObjectW(medium->hBitmap, sizeof shape, &shape)) {
		HDC from = CreateCompatibleDC(dc);
		HGDIOBJ before = SelectObject(from, medium->hBitmap);
		drawn = StretchBlt(dc, bounds->left, bounds->top, width, height, from, 0, 0, shape.bmWidth, shape.bmHeight, SRCCOPY);
		SelectObject(from, before);
		DeleteDC(from);
	} else {
		return DV_E_CLIPFORMAT;
	}
	return drawn ? S_OK : E_FAIL;
}

/* --- Streams. --- */

/* The bytes a picture is stored as, in memory of the process heap. */
static BYTE *bytes_of(CLIPFORMAT format, const STGMEDIUM *medium, ULONG *size)
{
	BYTE *bytes = NULL;
	*size = 0;
	if (!medium->hGlobal)
		return NULL;
	if (format == CF_ENHMETAFILE) {
		*size = GetEnhMetaFileBits(medium->hEnhMetaFile, 0, NULL);
		bytes = HeapAlloc(GetProcessHeap(), 0, *size + 1);
		if (bytes)
			GetEnhMetaFileBits(medium->hEnhMetaFile, *size, bytes);
		return bytes;
	}
	const void *data = GlobalLock(medium->hGlobal);
	if (!data)
		return NULL;
	if (format == CF_METAFILEPICT) {
		const METAFILEPICT *picture = data;
		*size = GetMetaFileBitsEx(picture->hMF, 0, NULL);
		bytes = HeapAlloc(GetProcessHeap(), 0, *size + 1);
		if (bytes)
			GetMetaFileBitsEx(picture->hMF, *size, bytes);
	} else {
		*size = (ULONG)GlobalSize(medium->hGlobal);
		bytes = HeapAlloc(GetProcessHeap(), 0, *size + 1);
		if (bytes)
			CopyMemory(bytes, data, *size);
	}
	GlobalUnlock(medium->hGlobal);
	return bytes;
}

static HRESULT medium_from(CLIPFORMAT format, const BYTE *bytes, ULONG size, const SIZEL *extent, STGMEDIUM *medium)
{
	ZeroMemory(medium, sizeof *medium);
	if (format == CF_ENHMETAFILE) {
		medium->hEnhMetaFile = SetEnhMetaFileBits(size, bytes);
		medium->tymed = medium->hEnhMetaFile ? TYMED_ENHMF : TYMED_NULL;
		return medium->hEnhMetaFile ? S_OK : DV_E_STGMEDIUM;
	}
	const BOOL metafile = format == CF_METAFILEPICT;
	medium->hGlobal = GlobalAlloc(GMEM_MOVEABLE, metafile ? sizeof(METAFILEPICT) : size ? size : 1);
	void *data = medium->hGlobal ? GlobalLock(medium->hGlobal) : NULL;
	if (!data)
		return E_OUTOFMEMORY;
	if (metafile) {
		METAFILEPICT *picture = data;
		picture->mm = MM_ANISOTROPIC;
		picture->xExt = extent->cx;
		picture->yExt = extent->cy < 0 ? -extent->cy : extent->cy;
		picture->hMF = SetMetaFileBitsEx(size, bytes);
	} else {
		CopyMemory(data, bytes, size);
	}
	const BOOL whole = !metafile || ((METAFILEPICT *)data)->hMF;
	GlobalUnlock(medium->hGlobal);
	if (!whole) {
		GlobalFree(medium->hGlobal);
		medium->hGlobal = NULL;
		return DV_E_STGMEDIUM;
	}
	medium->tymed = metafile ? TYMED_MFPICT : TYMED_HGLOBAL;
	return S_OK;
}

/* --- Handles as bytes: a picture with its size before its metafile, a bitmap as a device independent one, a palette as its colours. --- */

static BYTE *with_extent(HGLOBAL memory, ULONG *size)
{
	const STGMEDIUM medium = {TYMED_MFPICT, {.hGlobal = memory}};
	ULONG bits;
	BYTE *bytes = bytes_of(CF_METAFILEPICT, &medium, &bits), *whole = HeapAlloc(GetProcessHeap(), 0, bits + 12);
	const METAFILEPICT *picture = bytes && whole ? GlobalLock(memory) : NULL;
	if (picture) {
		const LONG shape[3] = {picture->mm, picture->xExt, picture->yExt};
		CopyMemory(whole, shape, sizeof shape);
		CopyMemory(whole + sizeof shape, bytes, bits);
		GlobalUnlock(memory);
		*size = bits + sizeof shape;
	}
	HeapFree(GetProcessHeap(), 0, bytes);
	if (picture)
		return whole;
	HeapFree(GetProcessHeap(), 0, whole);
	return NULL;
}

BYTE *raven_handle_bytes(CLIPFORMAT format, HANDLE handle, ULONG *size)
{
	STGMEDIUM medium = {raven_picture_medium(format), {.hGlobal = handle}};
	*size = 0;
	if (format == CF_METAFILEPICT)
		return with_extent(handle, size);
	if (format == CF_PALETTE) {
		BYTE *colours = HeapAlloc(GetProcessHeap(), 0, 256 * sizeof(PALETTEENTRY));
		if (colours)
			*size = GetPaletteEntries(handle, 0, 256, (PALETTEENTRY *)colours) * sizeof(PALETTEENTRY);
		return colours;
	}
	if (format != CF_BITMAP)
		return bytes_of(format, &medium, size);
	medium.hGlobal = raven_dib_of(handle);
	BYTE *bytes = bytes_of(CF_DIB, &medium, size);
	if (medium.hGlobal)
		GlobalFree(medium.hGlobal);
	return bytes;
}

ULONG raven_handle_size(CLIPFORMAT format, HANDLE handle)
{
	ULONG size;
	HeapFree(GetProcessHeap(), 0, raven_handle_bytes(format, handle, &size));
	return size;
}

HANDLE raven_handle_from(CLIPFORMAT format, const BYTE *bytes, ULONG size)
{
	STGMEDIUM medium;
	SIZEL extent = {0};
	LONG shape[3] = {MM_ANISOTROPIC};
	if (format == CF_METAFILEPICT && size >= sizeof shape) {
		CopyMemory(shape, bytes, sizeof shape);
		extent.cx = shape[1];
		extent.cy = shape[2];
		bytes += sizeof shape;
		size -= sizeof shape;
	}
	if (format == CF_PALETTE) {
		struct { WORD version, count; PALETTEENTRY entries[256]; } colours = {0x300, (WORD)(size / sizeof(PALETTEENTRY))};
		if (!colours.count || colours.count > 256)
			return NULL;
		CopyMemory(colours.entries, bytes, colours.count * sizeof(PALETTEENTRY));
		return CreatePalette((LOGPALETTE *)&colours);
	}
	if (format == CF_BITMAP) {
		const BITMAPINFOHEADER *header = (const BITMAPINFOHEADER *)bytes;
		HDC dc = GetDC(NULL);
		HBITMAP bitmap = size > sizeof *header ? CreateDIBitmap(dc, header, CBM_INIT, bits_of(header), (const BITMAPINFO *)header, DIB_RGB_COLORS) : NULL;
		ReleaseDC(NULL, dc);
		return bitmap;
	}
	if (FAILED(medium_from(format, bytes, size, &extent, &medium)))
		return NULL;
	if (format == CF_METAFILEPICT) {
		METAFILEPICT *picture = GlobalLock(medium.hGlobal);
		if (picture) {
			picture->mm = shape[0];
			GlobalUnlock(medium.hGlobal);
		}
	}
	return medium.hGlobal;
}

/* A format of the system is its number after a mark; one a program registered is its name. */
static HRESULT save_format(IStream *stream, CLIPFORMAT format)
{
	const DWORD standard[2] = {0xffffffff, format}, none = 0;
	char name[256];
	if (!format)
		return raven_write(stream, &none, 4);
	if (format < 0xc000)
		return raven_write(stream, standard, sizeof standard);
	const DWORD length = (DWORD)GetClipboardFormatNameA(format, name, sizeof name) + 1;
	const HRESULT result = raven_write(stream, &length, 4);
	return SUCCEEDED(result) ? raven_write(stream, name, length) : result;
}

static HRESULT load_format(IStream *stream, CLIPFORMAT *format)
{
	char name[256];
	DWORD length, number = 0;
	HRESULT result = raven_read(stream, &length, 4);
	*format = 0;
	if (FAILED(result) || !length)
		return result;
	if (length >= 0xfffffffe) {
		result = raven_read(stream, &number, 4);
		*format = (CLIPFORMAT)number;
		return result;
	}
	if (length >= sizeof name)
		return DV_E_CLIPFORMAT;
	result = raven_read(stream, name, length);
	name[length] = 0;
	if (SUCCEEDED(result))
		*format = (CLIPFORMAT)RegisterClipboardFormatA(name);
	return result;
}

typedef struct {
	DWORD aspect;
	LONG index;
	DWORD flags, reserved, width, height, size;
} stored_picture;

HRESULT raven_save_picture(IStream *stream, const FORMATETC *format, DWORD flags, const STGMEDIUM *medium)
{
	const DWORD device = 4;
	SIZEL extent = {0};
	stored_picture stored = {format->dwAspect, format->lindex, flags};
	BYTE *bytes = bytes_of(format->cfFormat, medium, &stored.size);
	raven_picture_extent(format->cfFormat, medium, &extent);
	stored.width = (DWORD)extent.cx;
	stored.height = (DWORD)extent.cy;
	HRESULT result = save_format(stream, format->cfFormat);
	if (SUCCEEDED(result))
		result = raven_write(stream, &device, 4);
	if (SUCCEEDED(result))
		result = raven_write(stream, &stored, sizeof stored);
	if (SUCCEEDED(result))
		result = raven_write(stream, bytes, stored.size);
	HeapFree(GetProcessHeap(), 0, bytes);
	return result;
}

HRESULT raven_load_picture(IStream *stream, FORMATETC *format, DWORD *flags, STGMEDIUM *medium)
{
	stored_picture stored;
	LARGE_INTEGER past = {{0}};
	STATSTG stat;
	DWORD device;
	ZeroMemory(medium, sizeof *medium);
	ZeroMemory(format, sizeof *format);
	HRESULT result = load_format(stream, &format->cfFormat);
	if (SUCCEEDED(result))
		result = raven_read(stream, &device, 4);
	if (SUCCEEDED(result) && device > 4) {
		past.QuadPart = device - 4;
		result = IStream_Seek(stream, past, STREAM_SEEK_CUR, NULL);
	}
	if (SUCCEEDED(result))
		result = raven_read(stream, &stored, sizeof stored);
	if (SUCCEEDED(result))
		result = IStream_Stat(stream, &stat, STATFLAG_NONAME);
	if (FAILED(result))
		return result;
	format->dwAspect = stored.aspect;
	format->lindex = stored.index;
	format->tymed = raven_picture_medium(format->cfFormat);
	if (!format->tymed)
		format->tymed = TYMED_HGLOBAL;
	*flags = stored.flags;
	/* An entry kept without its picture is as good as any other. */
	if (!stored.size)
		return S_OK;
	if (stored.size > stat.cbSize.QuadPart)
		return STG_E_READFAULT;
	const SIZEL extent = {(LONG)stored.width, (LONG)stored.height};
	BYTE *bytes = HeapAlloc(GetProcessHeap(), 0, stored.size);
	result = bytes ? raven_read(stream, bytes, stored.size) : E_OUTOFMEMORY;
	if (SUCCEEDED(result))
		result = medium_from(format->cfFormat, bytes, stored.size, &extent, medium);
	HeapFree(GetProcessHeap(), 0, bytes);
	return result;
}

/* --- Pictures without a program. --- */

static const CLSID static_classes[] = {
	[STATIC_METAFILE] = {0x00000315, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
	[STATIC_DIB] = {0x00000316, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
	[STATIC_ENHANCED] = {0x00000319, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
};
const CLSID raven_link_class = {0x00000300, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

static_kind raven_static_class(REFCLSID clsid)
{
	int kind;
	for (kind = STATIC_METAFILE; kind <= STATIC_ENHANCED; ++kind)
		if (IsEqualCLSID(clsid, &static_classes[kind]))
			return (static_kind)kind;
	return STATIC_NONE;
}

const CLSID *raven_class_of_static(static_kind kind)
{
	return &static_classes[kind];
}

BOOL raven_handler_class(REFCLSID clsid)
{
	return raven_static_class(clsid) != STATIC_NONE || IsEqualCLSID(clsid, &raven_link_class);
}
