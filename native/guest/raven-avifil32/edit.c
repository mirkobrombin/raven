/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Streams made of pieces of others, files made of streams, and both on the clipboard. */
#include "avi.h"

/* ---- A stream of pieces ---- */

typedef struct {
	IAVIStream *from;
	LONG start, length;
	IGetFrame *frames;
} piece;

typedef struct {
	IAVIStream face;
	IAVIEditStream edit;
	LONG references;
	AVISTREAMINFOW info;
	piece *pieces;
	UINT count;
	/* Whether frames are given as pictures, which they are once pieces do not fit together as they are. */
	BOOL pictures;
} editable;

#define EDITABLE_OF(face) ((editable *)(face))
#define FROM_EDIT(face) CONTAINING_RECORD(face, editable, edit)

static HRESULT WINAPI editable_query(IAVIStream *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IAVIStream))
		*out = face;
	else if (IsEqualIID(iid, &IID_IAVIEditStream))
		*out = &EDITABLE_OF(face)->edit;
	else
		return E_NOINTERFACE;
	IAVIStream_AddRef(face);
	return S_OK;
}

static ULONG WINAPI editable_reference(IAVIStream *face) { return InterlockedIncrement(&EDITABLE_OF(face)->references); }

static void leave(piece *one)
{
	AVIStreamGetFrameClose(one->frames);
	AVIStreamRelease(one->from);
}

static ULONG WINAPI editable_release(IAVIStream *face)
{
	editable *const self = EDITABLE_OF(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	for (UINT index = 0; index < self->count; ++index)
		leave(&self->pieces[index]);
	drop(self->pieces);
	drop(self);
	return 0;
}

static HRESULT WINAPI editable_create(IAVIStream *face, LPARAM one, LPARAM other) { return AVIERR_UNSUPPORTED; }

static HRESULT WINAPI editable_info(IAVIStream *face, AVISTREAMINFOW *info, LONG size)
{
	if (!info || size < 0)
		return AVIERR_BADPARAM;
	CopyMemory(info, &EDITABLE_OF(face)->info, at_most(size, sizeof *info));
	return size < (LONG)sizeof *info ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
}

/* The piece a place is in, which becomes a place of the stream the piece is from. */
static piece *piece_at(editable *self, LONG *position)
{
	LONG left = *position - (LONG)self->info.dwStart;
	for (UINT index = 0; left >= 0 && index < self->count; ++index) {
		if (left < self->pieces[index].length) {
			*position = self->pieces[index].start + left;
			return &self->pieces[index];
		}
		left -= self->pieces[index].length;
	}
	return NULL;
}

static LONG WINAPI editable_find(IAVIStream *face, LONG position, LONG flags)
{
	editable *const self = EDITABLE_OF(face);
	const LONG first = self->info.dwStart, end = first + self->info.dwLength, step = flags & FIND_NEXT ? 1 : -1;
	if (flags & FIND_FROM_START)
		position = first;
	if (step < 0 && position >= end)
		position = end - 1;
	if (step > 0 && position < first)
		position = first;
	if (flags & FIND_FORMAT)
		return step > 0 && position > first ? -1 : first;
	if (self->pictures || self->info.dwSampleSize || !(flags & (FIND_KEY | FIND_ANY)))
		return position >= first && position < end ? position : -1;
	for (; position >= first && position < end; position += step) {
		LONG inside = position;
		const piece *const one = piece_at(self, &inside);
		if (one && one->from->lpVtbl->FindSample(one->from, inside, FIND_PREV | (flags & (FIND_KEY | FIND_ANY))) == inside)
			return position;
	}
	return -1;
}

static BITMAPINFOHEADER *picture_at(piece *one, LONG inside)
{
	if (!one->frames)
		one->frames = AVIStreamGetFrameOpen(one->from, NULL);
	return AVIStreamGetFrame(one->frames, inside);
}

static HRESULT WINAPI editable_read_format(IAVIStream *face, LONG position, void *format, LONG *size)
{
	editable *const self = EDITABLE_OF(face);
	const BITMAPINFOHEADER *frame;
	LONG inside = position, room;
	piece *const one = piece_at(self, &inside);
	if (!size)
		return AVIERR_BADPARAM;
	if (!one)
		return AVIERR_NODATA;
	if (!self->pictures)
		return one->from->lpVtbl->ReadFormat(one->from, inside, format, size);
	if (!(frame = picture_at(one, inside)))
		return AVIERR_NOCOMPRESSOR;
	room = *size;
	*size = dib_header(frame);
	if (!format)
		return AVIERR_OK;
	CopyMemory(format, frame, at_most(room, *size));
	return room < *size ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
}

static HRESULT WINAPI editable_set_format(IAVIStream *face, LONG position, void *format, LONG size) { return AVIERR_UNSUPPORTED; }
