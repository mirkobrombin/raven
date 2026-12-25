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

static HRESULT WINAPI point_QueryInterface(IConnectionPoint *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IConnectionPoint) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IConnectionPoint_AddRef(face);
	return S_OK;
}

static ULONG WINAPI point_AddRef(IConnectionPoint *face) { return thing_AddRef(OWNER(face, point)); }
static ULONG WINAPI point_Release(IConnectionPoint *face) { return thing_Release(OWNER(face, point)); }

static HRESULT WINAPI point_GetConnectionInterface(IConnectionPoint *face, IID *out)
{
	*out = IID_IWinHttpRequestEvents;
	return S_OK;
}

static HRESULT WINAPI point_GetConnectionPointContainer(IConnectionPoint *face, IConnectionPointContainer **out)
{
	*out = &OWNER(face, point)->events.container;
	IConnectionPointContainer_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI point_Advise(IConnectionPoint *face, IUnknown *listener, DWORD *cookie)
{
	http *const self = OWNER(face, point);
	IUnknown *known;
	int index;
	if (!listener || !cookie)
		return E_POINTER;
	*cookie = 0;
	if (FAILED(IUnknown_QueryInterface(listener, &IID_IWinHttpRequestEvents, (void **)&known)))
		return CONNECT_E_CANNOTCONNECT;
	for (index = 0; index < (int)ARRAYSIZE(self->events.listeners); ++index)
		if (!self->events.listeners[index]) {
			self->events.listeners[index] = known;
			*cookie = (DWORD)index + 1;
			return S_OK;
		}
	IUnknown_Release(known);
	return CONNECT_E_ADVISELIMIT;
}

static HRESULT WINAPI point_Unadvise(IConnectionPoint *face, DWORD cookie)
{
	http *const self = OWNER(face, point);
	IUnknown *gone;
	if (!cookie || cookie > ARRAYSIZE(self->events.listeners) || !(gone = self->events.listeners[cookie - 1]))
		return CONNECT_E_NOCONNECTION;
	self->events.listeners[cookie - 1] = NULL;
	IUnknown_Release(gone);
	return S_OK;
}

static HRESULT WINAPI point_EnumConnections(IConnectionPoint *face, IEnumConnections **out) { return E_NOTIMPL; }

static IConnectionPointContainerVtbl container_methods = {container_QueryInterface, container_AddRef, container_Release, container_EnumConnectionPoints,
	container_FindConnectionPoint};
static IConnectionPointVtbl point_methods = {point_QueryInterface, point_AddRef, point_Release, point_GetConnectionInterface, point_GetConnectionPointContainer, point_Advise,
	point_Unadvise, point_EnumConnections};

HRESULT events_face(thing *base, REFIID riid, void **out)
{
	if (!IsEqualGUID(riid, &IID_IConnectionPointContainer))
		return E_NOINTERFACE;
	*out = &((http *)base)->events.container;
	thing_AddRef(base);
	return S_OK;
}

/* Only a thread of an apartment of its own has to be called back; others are called from anywhere. */
void events_start(http *self)
{
	APTTYPE apartment;
	APTTYPEQUALIFIER more;
	WNDCLASSW class = {.lpfnWndProc = events_proc, .hInstance = GetModuleHandleW(L"winhttpcom.dll"), .lpszClassName = L"RavenWinHttpRequest"};
	self->events.container.lpVtbl = &container_methods;
	self->events.point.lpVtbl = &point_methods;
	if (FAILED(CoGetApartmentType(&apartment, &more)) || (apartment != APTTYPE_STA && apartment != APTTYPE_MAINSTA))
		return;
	RegisterClassW(&class);
	self->events.window = CreateWindowExW(0, class.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, class.hInstance, NULL);
}

void events_end(http *self)
{
	int index;
	for (index = 0; index < (int)ARRAYSIZE(self->events.listeners); ++index)
		if (self->events.listeners[index])
			IUnknown_Release(self->events.listeners[index]);
	if (self->events.window)
		DestroyWindow(self->events.window);
}
