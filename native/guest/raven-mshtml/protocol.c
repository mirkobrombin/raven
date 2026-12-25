/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the protocols this library answers for whoever reads an address: res:, a resource of a module, and about:, what the
 * address itself says. All of it is there at once. */
#include "page.h"

typedef struct {
	IInternetProtocol face;
	LONG references;
	BYTE *bytes;
	DWORD size, at;
} reading;

static reading *of(IInternetProtocol *face) { return CONTAINING_RECORD(face, reading, face); }

static HRESULT WINAPI read_QueryInterface(IInternetProtocol *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IInternetProtocolRoot) || IsEqualGUID(riid, &IID_IInternetProtocol) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IInternetProtocol_AddRef(face);
	return S_OK;
}

static ULONG WINAPI read_AddRef(IInternetProtocol *face) { return InterlockedIncrement(&of(face)->references); }

static ULONG WINAPI read_Release(IInternetProtocol *face)
{
	reading *const self = of(face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		release_memory(self->bytes);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI read_Start(IInternetProtocol *face, LPCWSTR address, IInternetProtocolSink *sink, IInternetBindInfo *info, DWORD flags,
	HANDLE_PTR reserved)
{
	reading *const self = of(face);
	WCHAR *kind = NULL;
	release_memory(self->bytes);
	self->at = self->size = 0;
	if (!(self->bytes = fetch(address, &self->size, &kind))) {
		release_memory(kind);
		IInternetProtocolSink_ReportResult(sink, INET_E_DATA_NOT_AVAILABLE, 0, NULL);
		return INET_E_DATA_NOT_AVAILABLE;
	}
	if (kind && StrChrW(kind, ';'))
		*StrChrW(kind, ';') = 0;
	IInternetProtocolSink_ReportProgress(sink, BINDSTATUS_MIMETYPEAVAILABLE, kind ? kind : L"text/html");
	IInternetProtocolSink_ReportData(sink, BSCF_FIRSTDATANOTIFICATION | BSCF_LASTDATANOTIFICATION | BSCF_DATAFULLYAVAILABLE, self->size, self->size);
	IInternetProtocolSink_ReportResult(sink, S_OK, 0, NULL);
	release_memory(kind);
	return S_OK;
}

static HRESULT WINAPI read_Continue(IInternetProtocol *face, PROTOCOLDATA *data) { return S_OK; }
static HRESULT WINAPI read_Abort(IInternetProtocol *face, HRESULT reason, DWORD options) { return S_OK; }
static HRESULT WINAPI read_Terminate(IInternetProtocol *face, DWORD options) { return S_OK; }
static HRESULT WINAPI read_Suspend(IInternetProtocol *face) { return E_NOTIMPL; }
static HRESULT WINAPI read_Resume(IInternetProtocol *face) { return E_NOTIMPL; }

static HRESULT WINAPI read_Read(IInternetProtocol *face, void *into, ULONG size, ULONG *got)
{
	reading *const self = of(face);
	const ULONG count = min(size, self->size - self->at);
	if (count)
		CopyMemory(into, self->bytes + self->at, count);
	self->at += count;
	if (got)
		*got = count;
	return count == size ? S_OK : S_FALSE;
}

static HRESULT WINAPI read_Seek(IInternetProtocol *face, LARGE_INTEGER by, DWORD from, ULARGE_INTEGER *at) { return E_NOTIMPL; }
static HRESULT WINAPI read_LockRequest(IInternetProtocol *face, DWORD options) { return S_OK; }
static HRESULT WINAPI read_UnlockRequest(IInternetProtocol *face) { return S_OK; }

static IInternetProtocolVtbl read_methods = {read_QueryInterface, read_AddRef, read_Release, read_Start, read_Continue, read_Abort, read_Terminate,
	read_Suspend, read_Resume, read_Read, read_Seek, read_LockRequest, read_UnlockRequest};

HRESULT create_protocol(IUnknown *outer, REFIID riid, void **out)
{
	reading *const made = outer ? NULL : allocate(sizeof *made);
	HRESULT status;
	*out = NULL;
	if (!made)
		return outer ? CLASS_E_NOAGGREGATION : E_OUTOFMEMORY;
	made->face.lpVtbl = &read_methods;
	made->references = 1;
	InterlockedIncrement(&objects);
	status = IInternetProtocol_QueryInterface(&made->face, riid, out);
	IInternetProtocol_Release(&made->face);
	return status;
}
