/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: what the parts of mf.dll share. */
#pragma once

#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mmdeviceapi.h>
#include <string.h>
#include "../raven-media/mfactivate.h"
#include "../raven-media/mfattributes.h"
#include "../raven-media/mfclock.h"

#define EXPORT __declspec(dllexport)

static inline BOOL same(REFGUID left, REFGUID right) { return !memcmp(left, right, sizeof(GUID)); }

/* mfapi.h does not declare it. */
HRESULT WINAPI MFCreateCollection(IMFCollection **out);

/* Made and dropped with the library. */
void start_topologies(void);
void end_topologies(void);

/* The media source over a capture endpoint. */
HRESULT open_microphone(IMMDevice *device, IMFMediaSource **out);

/* The identity methods of an interface that is a member of an object, which has its own functions `reference` and `release` and finds the
 * interfaces with `query`. */
#define FACE_OF(object, iface, member, query) \
static object *of_##member(iface *self) { return CONTAINING_RECORD(self, object, member); } \
static HRESULT WINAPI member##_query(iface *self, REFIID iid, void **out) { return query(of_##member(self), iid, out); } \
static ULONG WINAPI member##_reference(iface *self) { return reference(of_##member(self)); } \
static ULONG WINAPI member##_release(iface *self) { return release(of_##member(self)); }

/* The methods of IMFMediaEventGenerator, over the event queue that the object keeps in `queue`. */
#define EVENTS(iface, member, queue) \
static HRESULT WINAPI member##_get_event(iface *self, DWORD flags, IMFMediaEvent **out) \
{ \
	return IMFMediaEventQueue_GetEvent(of_##member(self)->queue, flags, out); \
} \
static HRESULT WINAPI member##_begin_event(iface *self, IMFAsyncCallback *callback, IUnknown *state) \
{ \
	return IMFMediaEventQueue_BeginGetEvent(of_##member(self)->queue, callback, state); \
} \
static HRESULT WINAPI member##_end_event(iface *self, IMFAsyncResult *result, IMFMediaEvent **out) \
{ \
	return IMFMediaEventQueue_EndGetEvent(of_##member(self)->queue, result, out); \
} \
static HRESULT WINAPI member##_queue_event(iface *self, MediaEventType type, REFGUID extended, HRESULT code, const PROPVARIANT *value) \
{ \
	return IMFMediaEventQueue_QueueEventParamVar(of_##member(self)->queue, type, extended, code, value); \
}

/* The stream sink an output node stands for; a node that has yet to be activated has none. */
HRESULT sink_of_node(IMFTopologyNode *node, IMFStreamSink **out);
