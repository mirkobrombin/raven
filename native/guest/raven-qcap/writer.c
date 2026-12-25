/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the filter that writes a stream to a file. The times of a sample are the positions of its bytes, and a filter
 * that has to go back to what it wrote asks the pin for the file as an IStream. */
#include "qcap.h"

typedef struct {
	filter filter;
	IFileSinkFilter2 sink;
	IAMFilterMiscFlags flags;
	IUnknown *seeking;
	WCHAR *path;
	AM_MEDIA_TYPE type;
	DWORD mode;
	HANDLE file;
	CRITICAL_SECTION lock;
	/* All was written, and the graph has not been told of it. */
	BOOL ended, running;
} writer;

static ULONG reference_writer(writer *self) { return reference_filter(&self->filter); }
static ULONG release_writer(writer *self) { return release_filter(&self->filter); }
static HRESULT query_writer(writer *self, REFIID iid, void **out) { return query_filter(&self->filter, iid, out); }

FACE_OF(writer, IFileSinkFilter2, sink, query_writer, reference_writer, release_writer)
FACE_OF(writer, IAMFilterMiscFlags, flags, query_writer, reference_writer, release_writer)

static ULONG WINAPI flags_get(IAMFilterMiscFlags *self) { return (void)self, AM_FILTER_MISC_FLAGS_IS_RENDERER; }
static IAMFilterMiscFlagsVtbl flags_table = {flags_query, flags_reference, flags_release, flags_get};

/* ---- the name of the file ---- */

static WCHAR *copy_text(const WCHAR *text)
{
	const SIZE_T size = (lstrlenW(text) + 1) * sizeof *text;
	WCHAR *const made = CoTaskMemAlloc(size);
	if (made)
		memcpy(made, text, size);
	return made;
}

static HRESULT WINAPI sink_set_name(IFileSinkFilter2 *self, LPCOLESTR path, const AM_MEDIA_TYPE *type)
{
	writer *const mine = of_sink(self);
	/* A file without a type takes any stream of bytes. */
	AM_MEDIA_TYPE copy = {.majortype = MEDIATYPE_Stream};
	WCHAR *name;
	HRESULT status;
	if (!path)
		return E_POINTER;
	if (mine->filter.state != State_Stopped)
		return VFW_E_NOT_STOPPED;
	if (type && FAILED(status = copy_type(&copy, type)))
		return status;
	if (!(name = copy_text(path))) {
		clear_type(&copy);
		return E_OUTOFMEMORY;
	}
	CoTaskMemFree(mine->path);
	clear_type(&mine->type);
	mine->path = name;
	mine->type = copy;
	return S_OK;
}

static HRESULT WINAPI sink_name(IFileSinkFilter2 *self, LPOLESTR *path, AM_MEDIA_TYPE *type)
{
	writer *const mine = of_sink(self);
	if (!path)
		return E_POINTER;
	*path = NULL;
	if (mine->path && !(*path = copy_text(mine->path)))
		return E_OUTOFMEMORY;
	return type ? copy_type(type, &mine->type) : S_OK;
}

static HRESULT WINAPI sink_set_mode(IFileSinkFilter2 *self, DWORD mode)
{
	if (mode & ~(DWORD)AM_FILE_OVERWRITE)
		return E_INVALIDARG;
	of_sink(self)->mode = mode;
	return S_OK;
}
static HRESULT WINAPI sink_mode(IFileSinkFilter2 *self, DWORD *out) { return out ? (*out = of_sink(self)->mode, S_OK) : E_POINTER; }

static IFileSinkFilter2Vtbl sink_table = {sink_query, sink_reference, sink_release, sink_set_name, sink_name, sink_set_mode, sink_mode};
