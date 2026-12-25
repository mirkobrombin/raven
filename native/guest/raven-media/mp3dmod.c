/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven MP3 object component: mp3dmod.dll, the media object that reads MPEG layer 3 for programs and engines that decode sound themselves.
 *
 * It keeps the buffer it is given until all of its frames went out, and leaves out the silence that the format begins every sound with. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <cguid.h>
#include <mmreg.h>
#include <mediaobj.h>
#include <mediaerr.h>
#include <dmort.h>
#include <uuids.h>
#include <string.h>
#include "../raven-acm/layer3.h"

DEFINE_GUID(layer3_object, 0xbbeea841, 0x0a63, 0x4f52, 0xa7, 0xab, 0xa9, 0xb3, 0xa8, 0x4e, 0xd3, 0x8a);

/* The sounds the filters of the format are late by. */
enum { LATE = 528 };

typedef struct {
	IMediaObject face;
	LONG references;
	CRITICAL_SECTION lock;
	DMO_MEDIA_TYPE types[2];
	BOOL set[2];
	WAVEFORMATEX in, out;
	layer3 reader;
	SHORT sounds[LAYER3_MOST];
	IMediaBuffer *given;
	DWORD read;
	/* The part of a frame that a buffer ended with. */
	BYTE *held;
	DWORD held_size, held_room;
	/* The sounds still to be left out, those that went out since `since`, and the time of that. */
	DWORD late;
	ULONGLONG gone;
	REFERENCE_TIME since;
} object;

static volatile LONG objects;

static object *object_of(IMediaObject *self) { return CONTAINING_RECORD(self, object, face); }

static HRESULT WINAPI object_query(IMediaObject *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMediaObject) ? self : NULL;
	return *out ? InterlockedIncrement(&object_of(self)->references), S_OK : E_NOINTERFACE;
}
static ULONG WINAPI object_reference(IMediaObject *self) { return InterlockedIncrement(&object_of(self)->references); }

static void drop_buffer(object *self)
{
	if (self->given)
		IMediaBuffer_Release(self->given);
	self->given = NULL;
	self->read = 0;
}

static void restart(object *self)
{
	drop_buffer(self);
	memset(&self->reader, 0, sizeof self->reader);
	self->held_size = 0;
	self->late = LATE;
	self->gone = 0;
	self->since = 0;
}

static ULONG WINAPI object_release(IMediaObject *self)
{
	object *const gone = object_of(self);
	const ULONG left = InterlockedDecrement(&gone->references);
	if (!left) {
		drop_buffer(gone);
		for (int side = 0; side < 2; ++side)
			if (gone->set[side])
				MoFreeMediaType(&gone->types[side]);
		if (gone->held)
			HeapFree(GetProcessHeap(), 0, gone->held);
		DeleteCriticalSection(&gone->lock);
		HeapFree(GetProcessHeap(), 0, gone);
		InterlockedDecrement(&objects);
	}
	return left;
}

/* ---- the streams and their types ---- */
