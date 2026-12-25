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

/* The bytes of a frame, in the room of the object. */
static LONG fetch(frames *self, LONG position)
{
	LONG size = 0;
	if (FAILED(self->stream->lpVtbl->Read(self->stream, position, 1, NULL, 0, &size, NULL)))
		return -1;
	if (size > self->room) {
		void *const grown = regrab(self->data, size);
		if (!grown)
			return -1;
		self->data = grown;
		self->room = size;
	}
	return !size || SUCCEEDED(self->stream->lpVtbl->Read(self->stream, position, 1, self->data, self->room, &size, NULL)) ? size : -1;
}

/* Another number of bits is drawn, which every format of a DIB can be. */
static BOOL draw(frames *self)
{
	const HDC screen = GetDC(NULL), context = CreateCompatibleDC(screen);
	void *bits;
	const HBITMAP bitmap = CreateDIBSection(context, (const BITMAPINFO *)self->out, DIB_RGB_COLORS, &bits, NULL, 0);
	BOOL drawn = FALSE;
	if (bitmap) {
		const HGDIOBJ before = SelectObject(context, bitmap);
		SetStretchBltMode(context, COLORONCOLOR);
		drawn = StretchDIBits(context, 0, 0, self->out->biWidth, positive(self->out->biHeight), 0, 0, self->in->biWidth, positive(self->in->biHeight), self->data,
			(const BITMAPINFO *)self->in, DIB_RGB_COLORS, SRCCOPY) != (int)GDI_ERROR;
		GdiFlush();
		CopyMemory(picture(self), bits, dib_bits(self->out));
		SelectObject(context, before);
		DeleteObject(bitmap);
	}
	DeleteDC(context);
	ReleaseDC(NULL, screen);
	return drawn;
}

static BOOL show(frames *self, LONG position, DWORD flags)
{
	const LONG size = fetch(self, position);
	if (size < 0)
		return FALSE;
	/* A frame without bytes shows the one before it. */
	if (!size)
		return TRUE;
	if (self->codec) {
		self->in->biSizeImage = size;
		return ICDecompress(self->codec, flags, self->in, self->data, self->out, picture(self)) >= ICERR_OK;
	}
	if (size < (LONG)dib_bits(self->in))
		return FALSE;
	if (self->in->biBitCount == self->out->biBitCount && self->in->biWidth == self->out->biWidth && self->in->biHeight == self->out->biHeight &&
		self->in->biCompression == self->out->biCompression) {
		CopyMemory(picture(self), self->data, dib_bits(self->out));
		return TRUE;
	}
	return draw(self);
}

static void *WINAPI frames_get(IGetFrame *face, LONG position)
{
	frames *const self = FRAMES_OF(face);
	LONG at = position;
	if (!self->out || position < AVIStreamStart(self->stream) || position >= AVIStreamStart(self->stream) + AVIStreamLength(self->stream))
		return NULL;
	if (self->current == position)
		return self->out;
	/* From the key frame before it, unless the picture is already past that one. */
	if (self->codec) {
		at = AVIStreamFindSample(self->stream, position, FIND_PREV | FIND_KEY);
		if (at < 0)
			at = AVIStreamStart(self->stream);
		if (self->current >= at && self->current < position)
			at = self->current + 1;
	}
	for (; at <= position; ++at)
		if (!show(self, at, at < position ? ICDECOMPRESS_PREROLL : 0)) {
			self->current = -1;
			return NULL;
		}
	self->current = position;
	return self->out;
}

static HRESULT WINAPI frames_begin(IGetFrame *face, LONG start, LONG end, LONG rate) { return AVIERR_OK; }
static HRESULT WINAPI frames_end(IGetFrame *face) { return AVIERR_OK; }

static HRESULT WINAPI frames_format(IGetFrame *face, BITMAPINFOHEADER *wanted, void *bits, int x, int y, int width, int height)
{
	frames *const self = FRAMES_OF(face);
	BITMAPINFOHEADER asked;
	const BOOL screen = wanted == (BITMAPINFOHEADER *)AVIGETFRAMEF_BESTDISPLAYFMT;
	DWORD header;
	BITMAPINFOHEADER *out;
	stop(self);
	ZeroMemory(&asked, sizeof asked);
	if (wanted && !screen)
		asked = *wanted;
	asked.biSize = sizeof asked;
	asked.biPlanes = 1;
	asked.biCompression = wanted && !screen ? asked.biCompression : BI_RGB;
	asked.biWidth = width > 0 ? width : asked.biWidth ? asked.biWidth : self->in->biWidth;
	asked.biHeight = height > 0 ? height : asked.biHeight ? asked.biHeight : positive(self->in->biHeight);
	if (!asked.biBitCount)
		asked.biBitCount = screen ? 32 : plain(self->in) ? self->in->biBitCount : 24;
	if (plain(self->in) && self->in->biCompression == BI_BITFIELDS && asked.biBitCount == self->in->biBitCount && !wanted)
		asked.biCompression = BI_BITFIELDS;
	if (!plain(self->in)) {
		AVISTREAMINFOW info;
		self->stream->lpVtbl->Info(self->stream, &info, sizeof info);
		self->codec = ICLocate(ICTYPE_VIDEO, info.fccHandler, self->in, &asked, ICMODE_DECOMPRESS);
		if (!self->codec && !wanted)
			for (WORD depth = 32; !self->codec && depth >= 8; depth -= 8) {
				asked.biBitCount = depth;
				self->codec = ICLocate(ICTYPE_VIDEO, info.fccHandler, self->in, &asked, ICMODE_DECOMPRESS);
			}
		if (!self->codec)
			return AVIERR_NOCOMPRESSOR;
	}
	asked.biSizeImage = dib_bits(&asked);
	header = dib_header(&asked);
	if (!(out = grab(header + asked.biSizeImage)))
		return AVIERR_MEMORY;
	CopyMemory(out, &asked, sizeof asked);
	if (header > sizeof asked) {
		if (self->codec)
			ICDecompressGetPalette(self->codec, self->in, out);
		else if (dib_header(self->in) >= header)
			CopyMemory(out + 1, (const BYTE *)self->in + self->in->biSize, header - sizeof asked);
	}
	self->out = out;
	if (self->codec) {
		if (ICDecompressBegin(self->codec, self->in, self->out) != ICERR_OK) {
			stop(self);
			return AVIERR_COMPRESSOR;
		}
		self->begun = TRUE;
	}
	return AVIERR_OK;
}

static IGetFrameVtbl frames_table = {frames_query, frames_reference, frames_release, frames_get, frames_begin, frames_end, frames_format};

EXPORT PGETFRAME WINAPI AVIStreamGetFrameOpen(PAVISTREAM stream, LPBITMAPINFOHEADER wanted)
{
	AVISTREAMINFOW info;
	IGetFrame *own;
	frames *self;
	if (!stream || FAILED(stream->lpVtbl->Info(stream, &info, sizeof info)) || info.fccType != streamtypeVIDEO)
		return NULL;
	/* A stream may bring its own. */
	if (SUCCEEDED(IAVIStream_QueryInterface(stream, &IID_IGetFrame, (void **)&own))) {
		if (SUCCEEDED(own->lpVtbl->SetFormat(own, wanted, NULL, 0, 0, -1, -1)))
			return own;
		own->lpVtbl->Release(own);
		return NULL;
	}
	if (!(self = grab(sizeof *self)))
		return NULL;
	self->face.lpVtbl = &frames_table;
	self->references = 1;
	self->current = -1;
	self->stream = stream;
	IAVIStream_AddRef(self->stream);
	self->in = stream_format(stream, info.dwStart, &self->in_size);
	if (self->in && self->in_size >= (LONG)sizeof *self->in && SUCCEEDED(frames_format(&self->face, wanted, NULL, 0, 0, -1, -1)))
		return &self->face;
	frames_release(&self->face);
	return NULL;
}

EXPORT LPVOID WINAPI AVIStreamGetFrame(PGETFRAME frames, LONG position) { return frames ? frames->lpVtbl->GetFrame(frames, position) : NULL; }
EXPORT HRESULT WINAPI AVIStreamGetFrameClose(PGETFRAME frames)
{
	if (frames)
		frames->lpVtbl->Release(frames);
	return AVIERR_OK;
}

/* ---- Compressing ---- */

typedef struct {
	IAVIStream face;
	LONG references;
	IAVIStream *source;
	IGetFrame *frames;
	HIC codec;
	AVISTREAMINFOW info;
	AVICOMPRESSOPTIONS options;
	BITMAPINFOHEADER *in, *out;
	BYTE *data, *before;
	LONG room, size, current, last_key;
	DWORD flags;
} squeezed;

#define SQUEEZED_OF(face) ((squeezed *)(face))

static HRESULT WINAPI squeezed_query(IAVIStream *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IAVIStream))
		return E_NOINTERFACE;
	IAVIStream_AddRef(face);
	*out = face;
	return S_OK;
}

static ULONG WINAPI squeezed_reference(IAVIStream *face) { return InterlockedIncrement(&SQUEEZED_OF(face)->references); }

static ULONG WINAPI squeezed_release(IAVIStream *face)
{
	squeezed *const self = SQUEEZED_OF(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	if (self->codec) {
		if (self->room)
			ICCompressEnd(self->codec);
		ICClose(self->codec);
	}
	AVIStreamGetFrameClose(self->frames);
	IAVIStream_Release(self->source);
	drop(self->in);
	drop(self->out);
	drop(self->data);
	drop(self->before);
	drop(self);
	return 0;
}

/* Frames are compressed one after the other, each against the one before; going back starts again from the first. */
static BOOL squeeze(squeezed *self, LONG position)
{
	LONG at = self->current >= 0 && self->current <= position ? self->current + 1 : (LONG)self->info.dwStart;
	for (; at <= position; ++at) {
		const LONG since = at - self->last_key;
		const BOOL key = at == (LONG)self->info.dwStart || ((self->options.dwFlags & AVICOMPRESSF_KEYFRAMES) && self->options.dwKeyFrameEvery &&
			since >= (LONG)self->options.dwKeyFrameEvery);
		BITMAPINFOHEADER *const frame = AVIStreamGetFrame(self->frames, at);
		DWORD kind = 0, id = 0, most = 0;
		if (!frame)
			return FALSE;
		if ((self->options.dwFlags & AVICOMPRESSF_DATARATE) && self->options.dwBytesPerSecond)
			most = MulDiv(self->options.dwBytesPerSecond, self->info.dwScale, self->info.dwRate);
		self->out->biSizeImage = self->room;
		if (ICCompress(self->codec, key ? ICCOMPRESS_KEYFRAME : 0, self->out, self->data, self->in, (BYTE *)frame + dib_header(frame), &id, &kind, at, most,
			self->options.dwQuality, key ? NULL : self->in, key ? NULL : self->before) != ICERR_OK)
			return FALSE;
		self->size = self->out->biSizeImage;
		self->flags = kind & AVIIF_KEYFRAME;
		if (key || (kind & AVIIF_KEYFRAME))
			self->last_key = at;
		CopyMemory(self->before, (const BYTE *)frame + dib_header(frame), dib_bits(self->in));
		self->current = at;
	}
	return TRUE;
}

static HRESULT WINAPI squeezed_create(IAVIStream *face, LPARAM one, LPARAM other) { return AVIERR_UNSUPPORTED; }

static HRESULT WINAPI squeezed_info(IAVIStream *face, AVISTREAMINFOW *info, LONG size)
{
	if (!info || size < 0)
		return AVIERR_BADPARAM;
	CopyMemory(info, &SQUEEZED_OF(face)->info, at_most(size, sizeof *info));
	return size < (LONG)sizeof *info ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
}

static LONG WINAPI squeezed_find(IAVIStream *face, LONG position, LONG flags)
{
	squeezed *const self = SQUEEZED_OF(face);
	const LONG first = self->info.dwStart, end = first + self->info.dwLength, step = flags & FIND_NEXT ? 1 : -1;
	if (flags & FIND_FROM_START)
		position = first;
	if (position >= end && step < 0)
		position = end - 1;
	if (position < first || position >= end)
		return -1;
	if (flags & FIND_FORMAT)
		return step > 0 && position > first ? -1 : first;
	if (!(flags & FIND_KEY))
		return position;
	/* Whether a frame became a key shows only once it is compressed. */
	for (; position >= first && position < end; position += step)
		if (squeeze(self, position) && (self->flags & AVIIF_KEYFRAME))
			return position;
	return -1;
}

static HRESULT WINAPI squeezed_read_format(IAVIStream *face, LONG position, void *format, LONG *size)
{
	squeezed *const self = SQUEEZED_OF(face);
	const LONG needed = dib_header(self->out);
	LONG room;
	if (!size)
		return AVIERR_BADPARAM;
	room = *size;
	*size = needed;
	if (!format)
		return AVIERR_OK;
	CopyMemory(format, self->out, at_most(room, needed));
	return room < needed ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
}

static HRESULT WINAPI squeezed_set_format(IAVIStream *face, LONG position, void *format, LONG size) { return AVIERR_UNSUPPORTED; }

static HRESULT WINAPI squeezed_read(IAVIStream *face, LONG start, LONG samples, void *buffer, LONG room, LONG *bytes, LONG *count)
{
	squeezed *const self = SQUEEZED_OF(face);
	if (bytes)
		*bytes = 0;
	if (count)
		*count = 0;
	if (start < (LONG)self->info.dwStart || start >= (LONG)(self->info.dwStart + self->info.dwLength))
		return AVIERR_BADPARAM;
	if (self->current != start && !squeeze(self, start))
		return AVIERR_COMPRESSOR;
	if (bytes)
		*bytes = self->size;
	if (buffer) {
		if (room < self->size)
			return AVIERR_BUFFERTOOSMALL;
		CopyMemory(buffer, self->data, self->size);
	}
	if (count)
		*count = 1;
	return AVIERR_OK;
}

static HRESULT WINAPI squeezed_write(IAVIStream *face, LONG start, LONG samples, void *bytes, LONG size, DWORD flags, LONG *written, LONG *written_bytes)
{
	return AVIERR_READONLY;
}
static HRESULT WINAPI squeezed_delete(IAVIStream *face, LONG start, LONG samples) { return AVIERR_READONLY; }
static HRESULT WINAPI squeezed_read_data(IAVIStream *face, DWORD id, void *bytes, LONG *size)
{
	return AVIStreamReadData(SQUEEZED_OF(face)->source, id, bytes, size);
}
static HRESULT WINAPI squeezed_write_data(IAVIStream *face, DWORD id, void *bytes, LONG size) { return AVIERR_READONLY; }
static HRESULT WINAPI squeezed_set_info(IAVIStream *face, AVISTREAMINFOW *info, LONG size) { return AVIERR_READONLY; }

static IAVIStreamVtbl squeezed_table = {squeezed_query, squeezed_reference, squeezed_release, squeezed_create, squeezed_info, squeezed_find, squeezed_read_format,
	squeezed_set_format, squeezed_read, squeezed_write, squeezed_delete, squeezed_read_data, squeezed_write_data, squeezed_set_info};

static HRESULT start_codec(squeezed *self)
{
	const BITMAPINFOHEADER *const frame = AVIStreamGetFrame(self->frames, self->info.dwStart);
	LONG size;
	if (!frame)
		return AVIERR_INTERNAL;
	if (!(self->in = grab(dib_header(frame))) || !(self->before = grab(dib_bits(frame))))
		return AVIERR_MEMORY;
	CopyMemory(self->in, frame, dib_header(frame));
	if (!(self->codec = ICOpen(ICTYPE_VIDEO, self->options.fccHandler, ICMODE_COMPRESS)))
		return AVIERR_NOCOMPRESSOR;
	if (self->options.lpParms && self->options.cbParms)
		ICSetState(self->codec, self->options.lpParms, self->options.cbParms);
	if ((size = ICCompressGetFormatSize(self->codec, self->in)) < (LONG)sizeof *self->out)
		return AVIERR_CANTCOMPRESS;
	if (!(self->out = grab(size)))
		return AVIERR_MEMORY;
	if (ICCompressGetFormat(self->codec, self->in, self->out) != ICERR_OK)
		return AVIERR_CANTCOMPRESS;
	size = (LONG)ICCompressGetSize(self->codec, self->in, self->out);
	if (size <= 0)
		size = 2 * dib_bits(self->in) + 1024;
	if (!(self->data = grab(size)))
		return AVIERR_MEMORY;
	if (ICCompressBegin(self->codec, self->in, self->out) != ICERR_OK)
		return AVIERR_COMPRESSOR;
	self->room = size;
	return AVIERR_OK;
}

EXPORT HRESULT WINAPI AVIMakeCompressedStream(PAVISTREAM *out, PAVISTREAM source, AVICOMPRESSOPTIONS *options, CLSID *handler)
{
	AVISTREAMINFOW info;
	squeezed *self;
	HRESULT status;
	if (!out || !source || !options)
		return AVIERR_BADPARAM;
	*out = NULL;
	if (FAILED(status = source->lpVtbl->Info(source, &info, sizeof info)))
		return status;
	if (info.fccType == streamtypeAUDIO && options->lpFormat)
		return convert_sound(out, source, &info, options);
	/* Without a compressor, or with the one that does nothing, the stream is as it was. */
	if (info.fccType != streamtypeVIDEO || !options->fccHandler || options->fccHandler == comptypeDIB) {
		*out = source;
		IAVIStream_AddRef(*out);
		return AVIERR_OK;
	}
	if (!(self = grab(sizeof *self)))
		return AVIERR_MEMORY;
	self->face.lpVtbl = &squeezed_table;
	self->references = 1;
	self->current = -1;
	self->info = info;
	self->options = *options;
	self->options.lpFormat = NULL;
	self->info.fccHandler = options->fccHandler;
	self->info.dwQuality = options->dwQuality;
	self->info.dwSampleSize = 0;
	self->source = source;
	IAVIStream_AddRef(self->source);
	self->frames = AVIStreamGetFrameOpen(source, NULL);
	status = self->frames ? start_codec(self) : AVIERR_NOCOMPRESSOR;
	self->options.lpParms = NULL;
	if (FAILED(status)) {
		squeezed_release(&self->face);
		return status;
	}
	self->info.dwSuggestedBufferSize = self->room;
	*out = &self->face;
	return AVIERR_OK;
}
