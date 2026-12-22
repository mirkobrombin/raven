/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The platform of Media Foundation: work queues, events, descriptors, attributes as bytes, the device manager and image buffers. With
 * --texture, the buffers over a Direct3D 11 texture. The exit code says which part went wrong. */
#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ole2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <d3d11.h>

/* There is no C library here, and the compiler calls for these two. */
int memcmp(const void *left, const void *right, size_t size)
{
	const unsigned char *a = left, *b = right;
	for (; size; --size, ++a, ++b)
		if (*a != *b)
			return *a - *b;
	return 0;
}

void *memset(void *out, int value, size_t size)
{
	for (unsigned char *at = out; size; --size)
		*at++ = (unsigned char)value;
	return out;
}

static const GUID some_key = {0x5d1c0c1a, 0x7a35, 0x4f0e, {0x9b, 0x11, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06}};
static const GUID other_key = {0x5d1c0c1b, 0x7a35, 0x4f0e, {0x9b, 0x11, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06}};
static const GUID no_key;

/* A callback that notes the states it was called with. */
static HANDLE called;
static LONG calls;
static IUnknown *seen[8];
static HRESULT last_end;
static IMFMediaEventQueue *event_source;
static IMFMediaEvent *last_event;

static HRESULT WINAPI callback_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFAsyncCallback) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI callback_reference(IMFAsyncCallback *self) { return 2; }
static ULONG WINAPI callback_release(IMFAsyncCallback *self) { return 1; }
static HRESULT WINAPI callback_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static HRESULT WINAPI callback_invoke(IMFAsyncCallback *self, IMFAsyncResult *result)
{
	const LONG number = InterlockedIncrement(&calls);
	if (number <= 8)
		seen[number - 1] = IMFAsyncResult_GetStateNoAddRef(result);
	if (event_source)
		last_end = IMFMediaEventQueue_EndGetEvent(event_source, result, &last_event);
	ReleaseSemaphore(called, 1, NULL);
	return S_OK;
}

static IMFAsyncCallbackVtbl callback_table = {callback_query, callback_reference, callback_release, callback_parameters, callback_invoke};
static IMFAsyncCallback callback = {&callback_table}, other_callback = {&callback_table};

static BOOL wait_calls(LONG count)
{
	while (count--)
		if (WaitForSingleObject(called, 5000) != WAIT_OBJECT_0)
			return FALSE;
	return TRUE;
}
