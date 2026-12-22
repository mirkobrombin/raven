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
