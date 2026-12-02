/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* ninput.dll: the interaction contexts of interactioncontext.h, which turn the pointer frames a program feeds them into taps,
 * secondary taps and manipulations. One pointer is followed at a time, so a manipulation translates and never scales or rotates.
 * Nothing is recognised until configured, and only pointers added are looked at unless filtering is turned off, as documented. */
#define _WIN32_WINNT 0x0a00
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <interactioncontext.h>
#include <float.h>
#include <stddef.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
#define MAGIC 0x6e49634bU
/* The interactions a configuration names, by their identifiers. */
#define INTERACTIONS (INTERACTION_ID_CROSS_SLIDE + 1)
#define POINTERS 16

struct context {
	UINT32 magic;
	CRITICAL_SECTION lock;
	INTERACTION_CONTEXT_OUTPUT_CALLBACK callback;
	INTERACTION_CONTEXT_OUTPUT_CALLBACK2 callback2;
	void *data;
	UINT32 enabled[INTERACTIONS];
	UINT32 units, feedback, filter;
	float inertia[INERTIA_PARAMETER_EXPANSION_EXPANSION + 1], wheel[MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y + 1];
	float tap[2], hold[4], translation[2], cross_slide[CROSS_SLIDE_THRESHOLD_COUNT];
	UINT32 added[POINTERS], added_count;
	/* The pointer pressed: which one and which button, where it went down and was last seen, in pixels for the thresholds and in the
	 * units asked for in the output. */
	BOOL pressed, manipulating;
	UINT32 pointer, button;
	POINTER_INPUT_TYPE type;
	POINT down, last;
	float down_x, down_y, last_x, last_y;
	/* The last tap, for a double one. */
	DWORD tap_time;
	POINT tap_at;
	UINT32 taps;
};

static struct context *open_context(HINTERACTIONCONTEXT handle)
{
	struct context *self = (struct context *)handle;
	if (!self || self->magic != MAGIC)
		return NULL;
	EnterCriticalSection(&self->lock);
	return self;
}

static HRESULT done(struct context *self, HRESULT result)
{
	LeaveCriticalSection(&self->lock);
	return result;
}

EXPORT HRESULT WINAPI CreateInteractionContext(HINTERACTIONCONTEXT *out)
{
	if (!out)
		return E_POINTER;
	struct context *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	*out = (HINTERACTIONCONTEXT)self;
	if (!self)
		return E_OUTOFMEMORY;
	InitializeCriticalSection(&self->lock);
	self->magic = MAGIC;
	self->feedback = 1;
	self->filter = 1;
	for (UINT index = 0; index < ARRAYSIZE(self->inertia); index++)
		self->inertia[index] = FLT_MAX;
	for (UINT index = 0; index < ARRAYSIZE(self->wheel); index++)
		self->wheel[index] = 1.0f;
	self->tap[0] = self->tap[1] = 1.0f;
	self->translation[0] = self->translation[1] = 1.0f;
	return S_OK;
}

EXPORT HRESULT WINAPI DestroyInteractionContext(HINTERACTIONCONTEXT handle)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	self->magic = 0;
	LeaveCriticalSection(&self->lock);
	DeleteCriticalSection(&self->lock);
	HeapFree(GetProcessHeap(), 0, self);
	return S_OK;
}

EXPORT HRESULT WINAPI RegisterOutputCallbackInteractionContext(HINTERACTIONCONTEXT handle, INTERACTION_CONTEXT_OUTPUT_CALLBACK callback, void *data)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	self->callback = callback;
	self->callback2 = NULL;
	self->data = data;
	return done(self, S_OK);
}

EXPORT HRESULT WINAPI RegisterOutputCallbackInteractionContext2(HINTERACTIONCONTEXT handle, INTERACTION_CONTEXT_OUTPUT_CALLBACK2 callback, void *data)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	self->callback = NULL;
	self->callback2 = callback;
	self->data = data;
	return done(self, S_OK);
}

/* A configuration changes the interactions it names and leaves the others as they were. */
EXPORT HRESULT WINAPI SetInteractionConfigurationInteractionContext(HINTERACTIONCONTEXT handle, UINT32 count, const INTERACTION_CONTEXT_CONFIGURATION *entries)
{
	if (count && !entries)
		return E_POINTER;
	for (UINT32 index = 0; index < count; index++)
		if (entries[index].interactionId == INTERACTION_ID_NONE || entries[index].interactionId >= INTERACTIONS)
			return E_INVALIDARG;
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	for (UINT32 index = 0; index < count; index++)
		self->enabled[entries[index].interactionId] = entries[index].enable;
	return done(self, S_OK);
}

EXPORT HRESULT WINAPI GetInteractionConfigurationInteractionContext(HINTERACTIONCONTEXT handle, UINT32 count, INTERACTION_CONTEXT_CONFIGURATION *entries)
{
	if (count && !entries)
		return E_POINTER;
	for (UINT32 index = 0; index < count; index++)
		if (entries[index].interactionId == INTERACTION_ID_NONE || entries[index].interactionId >= INTERACTIONS)
			return E_INVALIDARG;
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	for (UINT32 index = 0; index < count; index++)
		entries[index].enable = self->enabled[entries[index].interactionId];
	return done(self, S_OK);
}

static UINT32 *property(struct context *self, INTERACTION_CONTEXT_PROPERTY which)
{
	switch (which) {
	case INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS: return &self->units;
	case INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK: return &self->feedback;
	case INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS: return &self->filter;
	default: return NULL;
	}
}

EXPORT HRESULT WINAPI SetPropertyInteractionContext(HINTERACTIONCONTEXT handle, INTERACTION_CONTEXT_PROPERTY which, UINT32 value)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	UINT32 *slot = property(self, which);
	if (!slot || value > 1)
		return done(self, E_INVALIDARG);
	*slot = value;
	return done(self, S_OK);
}

EXPORT HRESULT WINAPI GetPropertyInteractionContext(HINTERACTIONCONTEXT handle, INTERACTION_CONTEXT_PROPERTY which, UINT32 *value)
{
	if (!value)
		return E_POINTER;
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	UINT32 *slot = property(self, which);
	if (!slot)
		return done(self, E_INVALIDARG);
	*value = *slot;
	return done(self, S_OK);
}

