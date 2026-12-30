/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* An IStream over a Windows Runtime stream, as shcore's CreateStreamOverRandomAccessStream makes it: each call runs the stream's own
 * operation and waits for it. */
#define INITGUID
#include "winrt.h"

typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream random_type;
typedef __x_ABI_CWindows_CStorage_CStreams_CIInputStream input_type;
typedef __x_ABI_CWindows_CStorage_CStreams_CIOutputStream output_type;
typedef __x_ABI_CWindows_CStorage_CStreams_CIBuffer buffer_type;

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
