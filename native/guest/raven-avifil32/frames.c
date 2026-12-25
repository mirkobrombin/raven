/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The frames of a video stream as pictures, and streams that compress the ones of another. */
#include "avi.h"

DWORD dib_header(const BITMAPINFOHEADER *format)
{
	const DWORD colors = format->biClrUsed ? format->biClrUsed : format->biBitCount <= 8 ? 1u << format->biBitCount : 0;
	return format->biSize + (format->biBitCount <= 8 || format->biClrUsed ? colors * sizeof(RGBQUAD) : 0) +
		(format->biCompression == BI_BITFIELDS && format->biSize == sizeof *format ? 3 * sizeof(DWORD) : 0);
}

static DWORD row_bytes(const BITMAPINFOHEADER *format) { return (format->biWidth * format->biBitCount + 31) / 32 * 4; }

DWORD dib_bits(const BITMAPINFOHEADER *format)
{
	return format->biCompression == BI_RGB || format->biCompression == BI_BITFIELDS || !format->biSizeImage ? row_bytes(format) * positive(format->biHeight) :
		format->biSizeImage;
}

static BOOL plain(const BITMAPINFOHEADER *format) { return format->biCompression == BI_RGB || format->biCompression == BI_BITFIELDS; }

/* ---- Decompressing ---- */

typedef struct {
	IGetFrame face;
	LONG references;
	IAVIStream *stream;
	HIC codec;
	BITMAPINFOHEADER *in, *out;
	LONG in_size;
	void *data;
	LONG room;
	/* The frame that is in the picture now. */
	LONG current;
	BOOL begun;
} frames;

#define FRAMES_OF(face) ((frames *)(face))

static HRESULT WINAPI frames_query(IGetFrame *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IGetFrame))
		return E_NOINTERFACE;
	face->lpVtbl->AddRef(face);
	*out = face;
	return S_OK;
}

static ULONG WINAPI frames_reference(IGetFrame *face) { return InterlockedIncrement(&FRAMES_OF(face)->references); }

static void stop(frames *self)
{
	if (self->codec) {
		if (self->begun)
			ICDecompressEnd(self->codec);
		ICClose(self->codec);
	}
	self->codec = NULL;
	self->begun = FALSE;
	drop(self->out);
	self->out = NULL;
	self->current = -1;
}

static ULONG WINAPI frames_release(IGetFrame *face)
{
	frames *const self = FRAMES_OF(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	stop(self);
	IAVIStream_Release(self->stream);
	drop(self->in);
	drop(self->data);
	drop(self);
	return 0;
}

static BYTE *picture(frames *self) { return (BYTE *)self->out + dib_header(self->out); }
