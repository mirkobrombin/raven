/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven winhttpcom component: those who listen to a request. They are called on the thread that made it when it has messages, so that a
 * program with one thread needs no care. */
#include "winhttpcom.h"

typedef struct {
	int event;
	DWORD size;
	const void *data;
} told;

#define OWNER(face, member) ((http *)((char *)(face) - offsetof(http, events.member)))

/* ---- telling ---- */

static void call_listeners(http *self, const told *what)
{
	int index;
	for (index = 0; index < (int)ARRAYSIZE(self->events.listeners); ++index) {
		IWinHttpRequestEvents *const one = (IWinHttpRequestEvents *)self->events.listeners[index];
		if (!one)
			continue;
		if (what->event == EVENT_START) {
			DWORD status = 0, size = sizeof status;
			WCHAR *const kind = answer_header(self, WINHTTP_QUERY_CONTENT_TYPE, NULL);
			const BSTR text = SysAllocString(kind ? kind : L"");
			WinHttpQueryHeaders(self->request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
			one->lpVtbl->OnResponseStart(one, (LONG)status, text);
			SysFreeString(text);
			release_memory(kind);
		} else if (what->event == EVENT_DATA) {
			SAFEARRAY *bytes = SafeArrayCreateVector(VT_UI1, 0, what->size);
			void *place;
			if (bytes && SUCCEEDED(SafeArrayAccessData(bytes, &place))) {
				memcpy(place, what->data, what->size);
				SafeArrayUnaccessData(bytes);
				one->lpVtbl->OnResponseDataAvailable(one, &bytes);
			}
			SafeArrayDestroy(bytes);
		} else if (what->event == EVENT_FINISHED) {
			one->lpVtbl->OnResponseFinished(one);
		} else {
			WCHAR message[256] = L"";
			BSTR text;
			FormatMessageW(FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, GetModuleHandleW(L"winhttp.dll"), what->size, 0, message,
				ARRAYSIZE(message), NULL);
			text = SysAllocString(message);
			one->lpVtbl->OnError(one, (LONG)what->size, text);
			SysFreeString(text);
		}
	}
}

static LRESULT CALLBACK events_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_APP) {
		call_listeners((http *)wparam, (const told *)lparam);
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

void events_tell(http *self, int event, const void *data, DWORD size)
{
	const told what = {event, size, data};
	int index = 0;
	while (index < (int)ARRAYSIZE(self->events.listeners) && !self->events.listeners[index])
		++index;
	/* A request nobody waits for any more says nothing. */
	if (index == (int)ARRAYSIZE(self->events.listeners) || self->aborted)
		return;
	if (self->events.window)
		SendMessageW(self->events.window, WM_APP, (WPARAM)self, (LPARAM)&what);
	else
		call_listeners(self, &what);
}

/* ---- the connection point ---- */

static HRESULT WINAPI container_QueryInterface(IConnectionPointContainer *face, REFIID riid, void **out) { return thing_QueryInterface(OWNER(face, container), riid, out); }
static ULONG WINAPI container_AddRef(IConnectionPointContainer *face) { return thing_AddRef(OWNER(face, container)); }
static ULONG WINAPI container_Release(IConnectionPointContainer *face) { return thing_Release(OWNER(face, container)); }
static HRESULT WINAPI container_EnumConnectionPoints(IConnectionPointContainer *face, IEnumConnectionPoints **out) { return E_NOTIMPL; }

static HRESULT WINAPI container_FindConnectionPoint(IConnectionPointContainer *face, REFIID riid, IConnectionPoint **out)
{
	*out = NULL;
	if (!IsEqualGUID(riid, &IID_IWinHttpRequestEvents))
		return CONNECT_E_NOCONNECTION;
	*out = &OWNER(face, container)->events.point;
	IConnectionPoint_AddRef(*out);
	return S_OK;
}
