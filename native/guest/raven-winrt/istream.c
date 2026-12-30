/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* An IStream over a Windows Runtime stream, as shcore's CreateStreamOverRandomAccessStream makes it: each call runs the stream's own
 * operation and waits for it. */
#define INITGUID
#include "winrt.h"

typedef winrt_random_stream random_type;
typedef __x_ABI_CWindows_CStorage_CStreams_CIInputStream input_type;
typedef __x_ABI_CWindows_CStorage_CStreams_CIOutputStream output_type;
typedef __x_ABI_CWindows_CStorage_CStreams_CIBuffer buffer_type;

static const IID iid_random_stream = {0x905a0fe1, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};

#define PIECE (1u << 20)

struct over {
	const IStreamVtbl *table;
	LONG refs;
	random_type *stream;
	/* NULL for one that can only be written, or only read. */
	input_type *input;
	output_type *output;
};

static struct over *over_of(IStream *face) { return (struct over *)face; }

static HRESULT WINAPI over_query(IStream *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_ISequentialStream) && !IsEqualGUID(iid, &IID_IStream) &&
		!IsEqualGUID(iid, &IID_IAgileObject))
		return E_NOINTERFACE;
	InterlockedIncrement(&over_of(face)->refs);
	*out = face;
	return S_OK;
}

static ULONG WINAPI over_add_ref(IStream *face) { return InterlockedIncrement(&over_of(face)->refs); }

static ULONG WINAPI over_release(IStream *face)
{
	struct over *self = over_of(face);
	const LONG left = InterlockedDecrement(&self->refs);
	if (!left) {
		winrt_put(self->input);
		winrt_put(self->output);
		winrt_put(self->stream);
		WINRT_FREE(self);
	}
	return left;
}

/* Reads at most a piece, straight into a buffer of the stream's kind. */
static HRESULT read_piece(struct over *self, BYTE *bytes, UINT32 size, UINT32 *done)
{
	buffer_type *room = NULL, *filled = NULL;
	void *operation = NULL;
	BYTE *from;
	HRESULT result = winrt_buffer(NULL, 0, size, &room);
	*done = 0;
	if (SUCCEEDED(result))
		result = self->input->lpVtbl->ReadAsync(self->input, room, size, 0, (void *)&operation);
	if (SUCCEEDED(result))
		result = winrt_wait(operation, TRUE, &filled);
	if (SUCCEEDED(result) && filled && SUCCEEDED(result = winrt_buffer_bytes(filled, &from, done))) {
		*done = min(*done, size);
		CopyMemory(bytes, from, *done);
	}
	winrt_put(operation);
	winrt_put(filled);
	winrt_put(room);
	return result;
}

static HRESULT WINAPI over_read(IStream *face, void *bytes, ULONG size, ULONG *read)
{
	struct over *self = over_of(face);
	ULONG total = 0;
	UINT32 done = 1;
	HRESULT result = !bytes ? STG_E_INVALIDPOINTER : self->input ? S_OK : STG_E_ACCESSDENIED;
	while (SUCCEEDED(result) && done && total < size)
		if (SUCCEEDED(result = read_piece(self, (BYTE *)bytes + total, min(size - total, PIECE), &done)))
			total += done;
	if (read)
		*read = total;
	return FAILED(result) ? result : total < size ? S_FALSE : S_OK;
}

static HRESULT WINAPI over_write(IStream *face, const void *bytes, ULONG size, ULONG *written)
{
	struct over *self = over_of(face);
	ULONG total = 0;
	HRESULT result = !bytes ? STG_E_INVALIDPOINTER : self->output ? S_OK : STG_E_ACCESSDENIED;
	while (SUCCEEDED(result) && total < size) {
		const UINT32 piece = min(size - total, PIECE);
		buffer_type *buffer = NULL;
		void *operation = NULL;
		UINT32 done = 0;
		result = winrt_buffer((const BYTE *)bytes + total, piece, piece, &buffer);
		if (SUCCEEDED(result))
			result = self->output->lpVtbl->WriteAsync(self->output, buffer, (void *)&operation);
		if (SUCCEEDED(result))
			result = winrt_wait(operation, TRUE, &done);
		if (SUCCEEDED(result) && !done)
			result = STG_E_MEDIUMFULL;
		total += done;
		winrt_put(operation);
		winrt_put(buffer);
	}
	if (written)
		*written = total;
	return result;
}

static HRESULT WINAPI over_seek(IStream *face, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *now)
{
	random_type *stream = over_of(face)->stream;
	UINT64 from = 0;
	HRESULT result = origin == STREAM_SEEK_SET ? S_OK : origin == STREAM_SEEK_CUR ? stream->lpVtbl->get_Position(stream, &from) :
		origin == STREAM_SEEK_END ? stream->lpVtbl->get_Size(stream, &from) : STG_E_INVALIDFUNCTION;
	if (FAILED(result))
		return result;
	if (move.QuadPart < 0 && (UINT64)-move.QuadPart > from)
		return STG_E_INVALIDFUNCTION;
	from += move.QuadPart;
	if (SUCCEEDED(result = stream->lpVtbl->Seek(stream, from)) && now)
		now->QuadPart = from;
	return result;
}

static HRESULT WINAPI over_set_size(IStream *face, ULARGE_INTEGER size)
{
	random_type *stream = over_of(face)->stream;
	return stream->lpVtbl->put_Size(stream, size.QuadPart);
}

static HRESULT WINAPI over_copy(IStream *face, IStream *to, ULARGE_INTEGER size, ULARGE_INTEGER *read, ULARGE_INTEGER *written)
{
	BYTE *const piece = WINRT_ALLOC(65536);
	UINT64 taken = 0, given = 0;
	HRESULT result = !to ? STG_E_INVALIDPOINTER : piece ? S_OK : E_OUTOFMEMORY;
	while (result == S_OK && taken < size.QuadPart) {
		const ULONG wanted = (ULONG)min(size.QuadPart - taken, 65536);
		ULONG got = 0, put = 0;
		if (FAILED(result = over_read(face, piece, wanted, &got)) || !got)
			break;
		const HRESULT stored = to->lpVtbl->Write(to, piece, got, &put);
		taken += got;
		given += put;
		if (FAILED(stored))
			result = stored;
	}
	WINRT_FREE(piece);
	if (read)
		read->QuadPart = taken;
	if (written)
		written->QuadPart = given;
	return FAILED(result) ? result : S_OK;
}

static HRESULT WINAPI over_commit(IStream *face, DWORD flags)
{
	struct over *self = over_of(face);
	void *operation = NULL;
	boolean done = FALSE;
	if (!self->output)
		return S_OK;
	HRESULT result = self->output->lpVtbl->FlushAsync(self->output, (void *)&operation);
	if (SUCCEEDED(result))
		result = winrt_wait(operation, FALSE, &done);
	winrt_put(operation);
	return result;
}

static HRESULT WINAPI over_revert(IStream *face) { return S_OK; }
static HRESULT WINAPI over_lock(IStream *face, ULARGE_INTEGER at, ULARGE_INTEGER size, DWORD kind) { return STG_E_INVALIDFUNCTION; }
static HRESULT WINAPI over_unlock(IStream *face, ULARGE_INTEGER at, ULARGE_INTEGER size, DWORD kind) { return STG_E_INVALIDFUNCTION; }

static HRESULT WINAPI over_stat(IStream *face, STATSTG *out, DWORD flags)
{
	struct over *self = over_of(face);
	UINT64 size = 0;
	if (!out)
		return STG_E_INVALIDPOINTER;
	ZeroMemory(out, sizeof(*out));
	const HRESULT result = self->stream->lpVtbl->get_Size(self->stream, &size);
	out->type = STGTY_STREAM;
	out->cbSize.QuadPart = size;
	out->grfMode = !self->output ? STGM_READ : self->input ? STGM_READWRITE : STGM_WRITE;
	return result;
}

/* A clone has a position of its own, which begins where this one is. */
static HRESULT WINAPI over_clone(IStream *face, IStream **out)
{
	random_type *stream = over_of(face)->stream, *other = NULL;
	UINT64 position = 0;
	if (!out)
		return STG_E_INVALIDPOINTER;
	*out = NULL;
	HRESULT result = stream->lpVtbl->get_Position(stream, &position);
	if (SUCCEEDED(result))
		result = stream->lpVtbl->CloneStream(stream, &other);
	if (SUCCEEDED(result))
		result = other->lpVtbl->Seek(other, position);
	if (SUCCEEDED(result))
		result = winrt_istream_over(other, &IID_IStream, (void **)out);
	winrt_put(other);
	return result;
}

static const IStreamVtbl over_table = {over_query, over_add_ref, over_release, over_read, over_write, over_seek, over_set_size, over_copy,
	over_commit, over_revert, over_lock, over_unlock, over_stat, over_clone};

HRESULT winrt_istream_over(void *stream, REFIID iid, void **out)
{
	boolean can = FALSE;
	struct over *self;
	if (!stream || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (!(self = WINRT_ALLOC(sizeof(*self))))
		return E_OUTOFMEMORY;
	self->table = &over_table;
	self->refs = 1;
	HRESULT result = ((IUnknown *)stream)->lpVtbl->QueryInterface((IUnknown *)stream, &iid_random_stream,
		(void **)&self->stream);
	if (SUCCEEDED(result) && SUCCEEDED(self->stream->lpVtbl->get_CanRead(self->stream, &can)) && can)
		result = self->stream->lpVtbl->QueryInterface(self->stream, &IID___x_ABI_CWindows_CStorage_CStreams_CIInputStream, (void **)&self->input);
	can = FALSE;
	if (SUCCEEDED(result) && SUCCEEDED(self->stream->lpVtbl->get_CanWrite(self->stream, &can)) && can)
		result = self->stream->lpVtbl->QueryInterface(self->stream, &IID___x_ABI_CWindows_CStorage_CStreams_CIOutputStream, (void **)&self->output);
	if (SUCCEEDED(result))
		result = over_query((IStream *)self, iid, out);
	over_release((IStream *)self);
	return result;
}
