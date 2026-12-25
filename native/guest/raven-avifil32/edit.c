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

static HRESULT WINAPI editable_read(IAVIStream *face, LONG start, LONG samples, void *buffer, LONG room, LONG *bytes, LONG *count)
{
	editable *const self = EDITABLE_OF(face);
	const LONG each = self->info.dwSampleSize;
	LONG done = 0, inside = start;
	piece *one = piece_at(self, &inside);
	HRESULT status = AVIERR_OK;
	if (bytes)
		*bytes = 0;
	if (count)
		*count = 0;
	if (!one)
		return start == (LONG)(self->info.dwStart + self->info.dwLength) ? AVIERR_OK : AVIERR_BADPARAM;
	if (self->pictures) {
		const BITMAPINFOHEADER *const frame = picture_at(one, inside);
		LONG size;
		if (!frame)
			return AVIERR_NOCOMPRESSOR;
		size = dib_bits(frame);
		if (bytes)
			*bytes = size;
		if (buffer && room < size)
			return AVIERR_BUFFERTOOSMALL;
		if (buffer)
			CopyMemory(buffer, (const BYTE *)frame + dib_header(frame), size);
		if (count)
			*count = 1;
		return AVIERR_OK;
	}
	if (!each)
		return one->from->lpVtbl->Read(one->from, inside, 1, buffer, room, bytes, count);
	if (samples == AVISTREAMREAD_CONVENIENT)
		samples = at_most(one->start + one->length - inside, room ? room / each : self->info.dwLength);
	if (!samples)
		samples = room / each;
	while (one && done < samples && status == AVIERR_OK) {
		const LONG part = at_most(samples - done, one->start + one->length - inside);
		LONG got = 0;
		if (buffer && room < (done + 1) * each)
			break;
		status = one->from->lpVtbl->Read(one->from, inside, part, buffer ? (BYTE *)buffer + done * each : NULL, room - done * each, NULL, &got);
		if (!got)
			break;
		done += got;
		inside = start + done;
		one = piece_at(self, &inside);
	}
	if (done)
		status = AVIERR_OK;
	if (bytes)
		*bytes = done * each;
	if (count)
		*count = done;
	return status;
}

static HRESULT WINAPI editable_write(IAVIStream *face, LONG start, LONG samples, void *bytes, LONG size, DWORD flags, LONG *written, LONG *written_bytes)
{
	return AVIERR_UNSUPPORTED;
}

static HRESULT WINAPI editable_read_data(IAVIStream *face, DWORD id, void *bytes, LONG *size)
{
	editable *const self = EDITABLE_OF(face);
	return self->count ? AVIStreamReadData(self->pieces[0].from, id, bytes, size) : AVIERR_NODATA;
}
static HRESULT WINAPI editable_write_data(IAVIStream *face, DWORD id, void *bytes, LONG size) { return AVIERR_UNSUPPORTED; }

/* Makes a piece begin at a place counted from the start, and says which. */
static BOOL split(editable *self, LONG at, UINT *which)
{
	piece *pieces, *one;
	UINT index = 0;
	while (index < self->count && at >= self->pieces[index].length)
		at -= self->pieces[index++].length;
	*which = index;
	if (!at || index == self->count)
		return !at;
	if (!(pieces = regrab(self->pieces, (self->count + 1) * sizeof *pieces)))
		return FALSE;
	self->pieces = pieces;
	MoveMemory(pieces + index + 1, pieces + index, (self->count - index) * sizeof *pieces);
	++self->count;
	one = &pieces[index];
	one[1].start += at;
	one[1].length -= at;
	one[1].frames = NULL;
	one->length = at;
	AVIStreamAddRef(one->from);
	*which = index + 1;
	return TRUE;
}

/* Frames that build on others cannot begin a piece as they are. */
static void check_pictures(editable *self)
{
	if (self->info.fccType != streamtypeVIDEO || self->pictures)
		return;
	for (UINT index = 0; index < self->count; ++index) {
		const piece *const one = &self->pieces[index];
		if (one->from->lpVtbl->FindSample(one->from, one->start, FIND_PREV | FIND_KEY) != one->start &&
			(!index || self->pieces[index - 1].from != one->from || self->pieces[index - 1].start + self->pieces[index - 1].length != one->start))
			self->pictures = TRUE;
	}
	if (self->pictures)
		self->info.fccHandler = comptypeDIB;
}

static HRESULT WINAPI editable_delete(IAVIStream *face, LONG start, LONG samples)
{
	editable *const self = EDITABLE_OF(face);
	const LONG at = start - (LONG)self->info.dwStart;
	UINT first, last;
	if (at < 0 || samples < 0 || at + samples > (LONG)self->info.dwLength)
		return AVIERR_BADPARAM;
	if (!split(self, at, &first) || !split(self, at + samples, &last))
		return AVIERR_MEMORY;
	for (UINT index = first; index < last; ++index)
		leave(&self->pieces[index]);
	MoveMemory(self->pieces + first, self->pieces + last, (self->count - last) * sizeof *self->pieces);
	self->count -= last - first;
	self->info.dwLength -= samples;
	++self->info.dwEditCount;
	check_pictures(self);
	return AVIERR_OK;
}

static HRESULT make_editable(const AVISTREAMINFOW *info, editable **out);

/* ---- The changes to it ---- */

static HRESULT WINAPI edit_query(IAVIEditStream *face, REFIID iid, void **out) { return editable_query(&FROM_EDIT(face)->face, iid, out); }
static ULONG WINAPI edit_reference(IAVIEditStream *face) { return editable_reference(&FROM_EDIT(face)->face); }
static ULONG WINAPI edit_release(IAVIEditStream *face) { return editable_release(&FROM_EDIT(face)->face); }

static HRESULT insert(editable *self, UINT at, const piece *from, UINT count)
{
	piece *const pieces = regrab(self->pieces, (self->count + count) * sizeof *pieces);
	if (!pieces)
		return AVIERR_MEMORY;
	self->pieces = pieces;
	MoveMemory(pieces + at + count, pieces + at, (self->count - at) * sizeof *pieces);
	CopyMemory(pieces + at, from, count * sizeof *pieces);
	for (UINT index = at; index < at + count; ++index) {
		pieces[index].frames = NULL;
		AVIStreamAddRef(pieces[index].from);
		self->info.dwLength += pieces[index].length;
	}
	self->count += count;
	return AVIERR_OK;
}

static HRESULT WINAPI edit_copy(IAVIEditStream *face, LONG *start, LONG *length, IAVIStream **out)
{
	editable *const self = FROM_EDIT(face);
	editable *made;
	LONG at;
	UINT first, last;
	HRESULT status;
	if (!start || !length || !out)
		return AVIERR_BADPARAM;
	*out = NULL;
	at = *start - (LONG)self->info.dwStart;
	if (at < 0) {
		*length += at;
		*start = self->info.dwStart;
		at = 0;
	}
	*length = at_most(*length, (LONG)self->info.dwLength - at);
	if (*length < 0)
		return AVIERR_BADPARAM;
	if (!split(self, at, &first) || !split(self, at + *length, &last))
		return AVIERR_MEMORY;
	if (FAILED(status = make_editable(&self->info, &made)))
		return status;
	made->pictures = self->pictures;
	if (FAILED(status = insert(made, 0, self->pieces + first, last - first))) {
		editable_release(&made->face);
		return status;
	}
	check_pictures(made);
	*out = &made->face;
	return AVIERR_OK;
}

static HRESULT WINAPI edit_cut(IAVIEditStream *face, LONG *start, LONG *length, IAVIStream **out)
{
	const HRESULT status = edit_copy(face, start, length, out);
	return FAILED(status) ? status : editable_delete(&FROM_EDIT(face)->face, *start, *length);
}

static BOOL same_format(IAVIStream *one, LONG at, IAVIStream *other, LONG place)
{
	LONG size = 0, length = 0;
	void *const first = stream_format(one, at, &size), *const second = stream_format(other, place, &length);
	const BOOL same = first && second && size == length && RtlEqualMemory(first, second, size);
	drop(first);
	drop(second);
	return same;
}

static HRESULT WINAPI edit_paste(IAVIEditStream *face, LONG *position, LONG *length, IAVIStream *from, LONG start, LONG count)
{
	editable *const self = FROM_EDIT(face);
	AVISTREAMINFOW info;
	piece whole;
	LONG at;
	UINT place;
	HRESULT status;
	if (!position || !length || !from)
		return AVIERR_BADPARAM;
	if (FAILED(status = from->lpVtbl->Info(from, &info, sizeof info)))
		return status;
	if (info.fccType != self->info.fccType)
		return AVIERR_UNSUPPORTED;
	if (start == -1)
		start = info.dwStart;
	if (count == -1)
		count = info.dwStart + info.dwLength - start;
	at = *position - (LONG)self->info.dwStart;
	if (*position == -1 || at > (LONG)self->info.dwLength)
		at = self->info.dwLength;
	if (at < 0 || start < (LONG)info.dwStart || count < 0 || start + count > (LONG)(info.dwStart + info.dwLength))
		return AVIERR_BADPARAM;
	if (self->count && !same_format(&self->face, self->info.dwStart, from, start)) {
		/* Pictures of one size can follow each other whatever they were stored as; sounds cannot. */
		if (info.fccType != streamtypeVIDEO || info.rcFrame.right - info.rcFrame.left != self->info.rcFrame.right - self->info.rcFrame.left ||
			info.rcFrame.bottom - info.rcFrame.top != self->info.rcFrame.bottom - self->info.rcFrame.top)
			return AVIERR_UNSUPPORTED;
		self->pictures = TRUE;
		self->info.fccHandler = comptypeDIB;
	}
	if (!split(self, at, &place))
		return AVIERR_MEMORY;
	/* The pieces of another stream like this are taken over, so that copies do not lean on each other. */
	if (from->lpVtbl == self->face.lpVtbl && EDITABLE_OF(from) != self) {
		editable *const source = EDITABLE_OF(from);
		UINT first, last;
		if (!split(source, start - (LONG)info.dwStart, &first) || !split(source, start - (LONG)info.dwStart + count, &last))
			return AVIERR_MEMORY;
		status = insert(self, place, source->pieces + first, last - first);
	} else if (from->lpVtbl == self->face.lpVtbl) {
		IAVIStream *copy;
		if (SUCCEEDED(status = edit_copy(&self->edit, &start, &count, &copy))) {
			status = split(self, at, &place) ? insert(self, place, EDITABLE_OF(copy)->pieces, EDITABLE_OF(copy)->count) : AVIERR_MEMORY;
			IAVIStream_Release(copy);
		}
	} else {
		whole.from = from;
		whole.start = start;
		whole.length = count;
		status = insert(self, place, &whole, 1);
	}
	if (FAILED(status))
		return status;
	++self->info.dwEditCount;
	self->info.dwSuggestedBufferSize = max(self->info.dwSuggestedBufferSize, info.dwSuggestedBufferSize);
	check_pictures(self);
	*position = at + self->info.dwStart;
	*length = count;
	return AVIERR_OK;
}

static HRESULT WINAPI edit_clone(IAVIEditStream *face, IAVIStream **out)
{
	const editable *const self = FROM_EDIT(face);
	LONG start = self->info.dwStart, length = self->info.dwLength;
	return edit_copy(face, &start, &length, out);
}

static HRESULT set_info(editable *self, const AVISTREAMINFOW *info, LONG size)
{
	if (!info || size < (LONG)sizeof *info)
		return AVIERR_BADSIZE;
	self->info.wPriority = info->wPriority;
	self->info.wLanguage = info->wLanguage;
	self->info.dwScale = info->dwScale ? info->dwScale : self->info.dwScale;
	self->info.dwRate = info->dwRate ? info->dwRate : self->info.dwRate;
	self->info.dwQuality = info->dwQuality;
	self->info.rcFrame = info->rcFrame;
	self->info.dwStart = info->dwStart;
	CopyMemory(self->info.szName, info->szName, sizeof info->szName);
	++self->info.dwEditCount;
	return AVIERR_OK;
}

static HRESULT WINAPI edit_set_info(IAVIEditStream *face, AVISTREAMINFOW *info, LONG size) { return set_info(FROM_EDIT(face), info, size); }
static HRESULT WINAPI editable_set_info(IAVIStream *face, AVISTREAMINFOW *info, LONG size) { return set_info(EDITABLE_OF(face), info, size); }

static IAVIStreamVtbl editable_table = {editable_query, editable_reference, editable_release, editable_create, editable_info, editable_find, editable_read_format,
	editable_set_format, editable_read, editable_write, editable_delete, editable_read_data, editable_write_data, editable_set_info};
static IAVIEditStreamVtbl edit_table = {edit_query, edit_reference, edit_release, edit_cut, edit_copy, edit_paste, edit_clone, edit_set_info};

static HRESULT make_editable(const AVISTREAMINFOW *info, editable **out)
{
	editable *const self = *out = grab(sizeof *self);
	if (!self)
		return AVIERR_MEMORY;
	self->face.lpVtbl = &editable_table;
	self->edit.lpVtbl = &edit_table;
	self->references = 1;
	self->info = *info;
	self->info.dwStart = self->info.dwLength = self->info.dwEditCount = 0;
	return AVIERR_OK;
}

EXPORT HRESULT WINAPI CreateEditableStream(PAVISTREAM *out, PAVISTREAM source)
{
	AVISTREAMINFOW info;
	LONG position = 0, length;
	IAVIEditStream *edit;
	editable *made;
	HRESULT status;
	if (!out)
		return AVIERR_BADPARAM;
	*out = NULL;
	if (!source)
		return AVIERR_BADPARAM;
	if (SUCCEEDED(IAVIStream_QueryInterface(source, &IID_IAVIEditStream, (void **)&edit))) {
		status = edit->lpVtbl->Clone(edit, out);
		edit->lpVtbl->Release(edit);
		return status;
	}
	if (FAILED(status = source->lpVtbl->Info(source, &info, sizeof info)) || FAILED(status = make_editable(&info, &made)))
		return status;
	if (FAILED(status = edit_paste(&made->edit, &position, &length, source, -1, -1))) {
		editable_release(&made->face);
		return status;
	}
	made->info.dwStart = info.dwStart;
	made->info.dwEditCount = 0;
	*out = &made->face;
	return AVIERR_OK;
}

/* ---- A file of streams ---- */

typedef struct {
	IAVIFile face;
	LONG references;
	int count;
	IAVIStream *streams[1];
} bundle;

#define BUNDLE_OF(face) ((bundle *)(face))

static HRESULT WINAPI bundle_query(IAVIFile *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IAVIFile))
		return E_NOINTERFACE;
	IAVIFile_AddRef(face);
	*out = face;
	return S_OK;
}
static ULONG WINAPI bundle_reference(IAVIFile *face) { return InterlockedIncrement(&BUNDLE_OF(face)->references); }
static ULONG WINAPI bundle_release(IAVIFile *face)
{
	bundle *const self = BUNDLE_OF(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		for (int index = 0; index < self->count; ++index)
			AVIStreamRelease(self->streams[index]);
		drop(self);
	}
	return left;
}

static HRESULT WINAPI bundle_info(IAVIFile *face, AVIFILEINFOW *info, LONG size)
{
	const bundle *const self = BUNDLE_OF(face);
	AVIFILEINFOW all;
	if (!info || size < 0)
		return AVIERR_BADPARAM;
	ZeroMemory(&all, sizeof all);
	all.dwCaps = AVIFILECAPS_CANREAD | AVIFILECAPS_ALLKEYFRAMES | AVIFILECAPS_NOCOMPRESSION;
	all.dwStreams = self->count;
	all.dwScale = all.dwRate = 1;
	for (int index = 0; index < self->count; ++index) {
		AVISTREAMINFOW one;
		if (FAILED(AVIStreamInfoW(self->streams[index], &one, sizeof one)) || !one.dwScale || !one.dwRate)
			continue;
		if (!index) {
			all.dwScale = one.dwScale;
			all.dwRate = one.dwRate;
		}
		if (one.fccType == streamtypeVIDEO) {
			all.dwWidth = max(all.dwWidth, (DWORD)(one.rcFrame.right - one.rcFrame.left));
			all.dwHeight = max(all.dwHeight, (DWORD)(one.rcFrame.bottom - one.rcFrame.top));
		}
		all.dwSuggestedBufferSize = max(all.dwSuggestedBufferSize, one.dwSuggestedBufferSize);
		all.dwLength = max(all.dwLength, (DWORD)((ULONGLONG)(one.dwStart + one.dwLength) * one.dwScale * all.dwRate / ((ULONGLONG)one.dwRate * all.dwScale)));
	}
	CopyMemory(info, &all, at_most(size, sizeof all));
	return size < (LONG)sizeof all ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
}

static HRESULT WINAPI bundle_stream(IAVIFile *face, IAVIStream **out, DWORD type, LONG number)
{
	const bundle *const self = BUNDLE_OF(face);
	if (!out)
		return AVIERR_BADPARAM;
	*out = NULL;
	for (int index = 0; index < self->count; ++index) {
		AVISTREAMINFOW info;
		if ((!type || (SUCCEEDED(AVIStreamInfoW(self->streams[index], &info, sizeof info)) && info.fccType == type)) && number-- <= 0) {
			*out = self->streams[index];
			IAVIStream_AddRef(*out);
			return AVIERR_OK;
		}
	}
	return AVIERR_NODATA;
}

static HRESULT WINAPI bundle_create(IAVIFile *face, IAVIStream **out, AVISTREAMINFOW *info) { return AVIERR_UNSUPPORTED; }
static HRESULT WINAPI bundle_write(IAVIFile *face, DWORD id, void *bytes, LONG size) { return AVIERR_UNSUPPORTED; }
static HRESULT WINAPI bundle_read(IAVIFile *face, DWORD id, void *bytes, LONG *size) { return AVIERR_UNSUPPORTED; }
static HRESULT WINAPI bundle_end(IAVIFile *face) { return AVIERR_OK; }
static HRESULT WINAPI bundle_delete(IAVIFile *face, DWORD type, LONG number) { return AVIERR_UNSUPPORTED; }
static IAVIFileVtbl bundle_table = {bundle_query, bundle_reference, bundle_release, bundle_info, bundle_stream, bundle_create, bundle_write, bundle_read,
	bundle_end, bundle_delete};

EXPORT HRESULT WINAPI AVIMakeFileFromStreams(PAVIFILE *out, int count, PAVISTREAM *streams)
{
	bundle *self;
	if (!out || count < 0 || (count && !streams))
		return AVIERR_BADPARAM;
	*out = NULL;
	if (!(self = grab(sizeof *self + count * sizeof *streams)))
		return AVIERR_MEMORY;
	self->face.lpVtbl = &bundle_table;
	self->references = 1;
	self->count = count;
	for (int index = 0; index < count; ++index)
		AVIStreamAddRef(self->streams[index] = streams[index]);
	*out = &self->face;
	return AVIERR_OK;
}

/* ---- The clipboard ---- */

static HRESULT stream_of_picture(const BITMAPINFOHEADER *picture, SIZE_T size, IAVIStream **out)
{
	AVISTREAMINFOW info;
	IAVIFile *file;
	const DWORD header = size >= sizeof *picture ? dib_header(picture) : 0;
	HRESULT status;
	if (!header || header + (SIZE_T)dib_bits(picture) > size)
		return AVIERR_BADFORMAT;
	ZeroMemory(&info, sizeof info);
	info.fccType = streamtypeVIDEO;
	info.fccHandler = comptypeDIB;
	info.dwScale = info.dwRate = 1;
	SetRect(&info.rcFrame, 0, 0, picture->biWidth, positive(picture->biHeight));
	if (FAILED(status = temporary_file(&file)))
		return status;
	if (SUCCEEDED(status = file->lpVtbl->CreateStream(file, out, &info)) &&
		(FAILED(status = AVIStreamSetFormat(*out, 0, (void *)picture, header)) ||
		FAILED(status = AVIStreamWrite(*out, 0, 1, (BYTE *)picture + header, dib_bits(picture), AVIIF_KEYFRAME, NULL, NULL)))) {
		IAVIStream_Release(*out);
		*out = NULL;
	}
	IAVIFile_Release(file);
	return status;
}

EXPORT HRESULT WINAPI AVIMakeStreamFromClipboard(UINT format, HANDLE memory, PAVISTREAM *out)
{
	IAVIFile *file;
	void *bytes;
	HRESULT status;
	if (!out || !memory)
		return AVIERR_BADPARAM;
	*out = NULL;
	if (format != CF_DIB && format != CF_WAVE)
		return AVIERR_UNSUPPORTED;
	if (!(bytes = GlobalLock(memory)))
		return AVIERR_BADHANDLE;
	if (format == CF_DIB)
		status = stream_of_picture(bytes, GlobalSize(memory), out);
	else if (SUCCEEDED(status = file_of_bytes(bytes, GlobalSize(memory), &file))) {
		status = file->lpVtbl->GetStream(file, out, streamtypeAUDIO, 0);
		IAVIFile_Release(file);
	}
	GlobalUnlock(memory);
	return status;
}

/* The bytes of a file of one stream as WAV or of any as AVI. */
static HGLOBAL packed(IAVIFile *file, BOOL wave)
{
	IAVIStream *streams[32];
	IAVIFile *copy = NULL;
	HGLOBAL memory = NULL;
	int count = 0;
	while (count < (int)ARRAYSIZE(streams) && file->lpVtbl->GetStream(file, &streams[count], wave ? streamtypeAUDIO : 0, count) == AVIERR_OK)
		++count;
	if (count && !wave && SUCCEEDED(temporary_file(&copy)) && SUCCEEDED(copy_streams(copy, count, streams, NULL, NULL)))
		memory = bytes_of_file(copy);
	else if (count && wave) {
		WCHAR folder[MAX_PATH], path[MAX_PATH];
		if (GetTempPathW(MAX_PATH - 16, folder) && GetTempFileNameW(folder, L"avi", 0, path)) {
			if (SUCCEEDED(open_file(path, OF_CREATE | OF_READWRITE, TRUE, &copy)) && SUCCEEDED(copy_streams(copy, 1, streams, NULL, NULL)))
				memory = bytes_of_file(copy);
			AVIFileRelease(copy);
			copy = NULL;
			DeleteFileW(path);
		}
	}
	AVIFileRelease(copy);
	while (count--)
		IAVIStream_Release(streams[count]);
	return memory;
}

static HGLOBAL first_picture(IAVIFile *file)
{
	IAVIStream *stream;
	IGetFrame *frames;
	const BITMAPINFOHEADER *frame;
	HGLOBAL memory = NULL;
	if (file->lpVtbl->GetStream(file, &stream, streamtypeVIDEO, 0) != AVIERR_OK)
		return NULL;
	if ((frames = AVIStreamGetFrameOpen(stream, NULL)) && (frame = AVIStreamGetFrame(frames, AVIStreamStart(stream)))) {
		const DWORD size = dib_header(frame) + dib_bits(frame);
		if ((memory = GlobalAlloc(GMEM_MOVEABLE, size))) {
			CopyMemory(GlobalLock(memory), frame, size);
			GlobalUnlock(memory);
		}
	}
	AVIStreamGetFrameClose(frames);
	IAVIStream_Release(stream);
	return memory;
}

static void give(UINT format, HGLOBAL memory)
{
	if (memory && !SetClipboardData(format, memory))
		GlobalFree(memory);
}

EXPORT HRESULT WINAPI AVIPutFileOnClipboard(PAVIFILE file)
{
	IAVIStream *stream = NULL;
	BOOL sound;
	if (!file)
		return AVIERR_BADHANDLE;
	if (!OpenClipboard(NULL))
		return AVIERR_ERROR;
	EmptyClipboard();
	sound = file->lpVtbl->GetStream(file, &stream, streamtypeAUDIO, 0) == AVIERR_OK;
	AVIStreamRelease(stream);
	give(CF_RIFF, packed(file, FALSE));
	give(CF_DIB, first_picture(file));
	if (sound)
		give(CF_WAVE, packed(file, TRUE));
	CloseClipboard();
	return AVIERR_OK;
}

EXPORT HRESULT WINAPI AVIGetFromClipboard(PAVIFILE *out)
{
	static const UINT whole[] = {CF_RIFF, CF_WAVE};
	IAVIStream *stream;
	HANDLE memory;
	HRESULT status = AVIERR_OK;
	if (!out)
		return AVIERR_BADPARAM;
	*out = NULL;
	if (!OpenClipboard(NULL))
		return AVIERR_ERROR;
	for (UINT index = 0; index < ARRAYSIZE(whole) && !*out && status == AVIERR_OK; ++index)
		if ((memory = GetClipboardData(whole[index]))) {
			const void *const bytes = GlobalLock(memory);
			status = bytes ? file_of_bytes(bytes, GlobalSize(memory), out) : AVIERR_MEMORY;
			GlobalUnlock(memory);
		}
	if (!*out && status == AVIERR_OK && (memory = GetClipboardData(CF_DIB)) && SUCCEEDED(status = AVIMakeStreamFromClipboard(CF_DIB, memory, &stream))) {
		status = AVIMakeFileFromStreams(out, 1, &stream);
		IAVIStream_Release(stream);
	}
	CloseClipboard();
	return status;
}

EXPORT HRESULT WINAPI AVIClearClipboard(void)
{
	if (!OpenClipboard(NULL))
		return AVIERR_ERROR;
	EmptyClipboard();
	CloseClipboard();
	return AVIERR_OK;
}

/* ---- The class of files ---- */

static HRESULT WINAPI factory_query(IClassFactory *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IClassFactory) ? face : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI factory_reference(IClassFactory *face) { return 2; }
static ULONG WINAPI factory_release(IClassFactory *face) { return 1; }
static HRESULT WINAPI factory_create(IClassFactory *face, IUnknown *outer, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : empty_file(iid, out);
}
static HRESULT WINAPI factory_lock(IClassFactory *face, BOOL lock) { return S_OK; }
static IClassFactoryVtbl factory_table = {factory_query, factory_reference, factory_release, factory_create, factory_lock};
static IClassFactory factory = {&factory_table};

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID class, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return class->Data1 == 0x00020000 || class->Data1 == 0x00020003 ? factory_query(&factory, iid, out) : CLASS_E_CLASSNOTAVAILABLE;
}
EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
