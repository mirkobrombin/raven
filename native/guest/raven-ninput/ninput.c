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

/* The point one finger turns things around. No manipulation here rotates, so there is nothing to keep it for. */
EXPORT HRESULT WINAPI SetPivotInteractionContext(HINTERACTIONCONTEXT handle, FLOAT x, FLOAT y, FLOAT radius)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	return done(self, radius < 0 ? E_INVALIDARG : S_OK);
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

/* The tuning parameters are kept and answered back; the recogniser here uses only the system's drag and double click distances. */
static HRESULT set_parameter(HINTERACTIONCONTEXT handle, SIZE_T offset, UINT32 lowest, UINT32 size, UINT32 which, float value)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	if (which < lowest || which >= size)
		return done(self, E_INVALIDARG);
	((float *)((char *)self + offset))[which] = value;
	return done(self, S_OK);
}

static HRESULT get_parameter(HINTERACTIONCONTEXT handle, SIZE_T offset, UINT32 lowest, UINT32 size, UINT32 which, float *value)
{
	if (!value)
		return E_POINTER;
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	if (which < lowest || which >= size)
		return done(self, E_INVALIDARG);
	*value = ((float *)((char *)self + offset))[which];
	return done(self, S_OK);
}

#define PARAMETER(name, type, field, lowest) \
	EXPORT HRESULT WINAPI Set##name##ParameterInteractionContext(HINTERACTIONCONTEXT handle, type which, float value) \
	{ \
		return set_parameter(handle, offsetof(struct context, field), lowest, ARRAYSIZE(((struct context *)0)->field), which, value); \
	} \
	EXPORT HRESULT WINAPI Get##name##ParameterInteractionContext(HINTERACTIONCONTEXT handle, type which, float *value) \
	{ \
		return get_parameter(handle, offsetof(struct context, field), lowest, ARRAYSIZE(((struct context *)0)->field), which, value); \
	}

PARAMETER(Inertia, INERTIA_PARAMETER, inertia, 1)
PARAMETER(MouseWheel, MOUSE_WHEEL_PARAMETER, wheel, 1)
PARAMETER(Tap, TAP_PARAMETER, tap, 0)
PARAMETER(Hold, HOLD_PARAMETER, hold, 0)
PARAMETER(Translation, TRANSLATION_PARAMETER, translation, 0)

EXPORT HRESULT WINAPI SetCrossSlideParametersInteractionContext(HINTERACTIONCONTEXT handle, UINT32 count, CROSS_SLIDE_PARAMETER *entries)
{
	if (count && !entries)
		return E_POINTER;
	for (UINT32 index = 0; index < count; index++) {
		const HRESULT result = set_parameter(handle, offsetof(struct context, cross_slide), 0, CROSS_SLIDE_THRESHOLD_COUNT,
			entries[index].threshold, entries[index].distance);
		if (FAILED(result))
			return result;
	}
	return S_OK;
}

EXPORT HRESULT WINAPI GetCrossSlideParameterInteractionContext(HINTERACTIONCONTEXT handle, CROSS_SLIDE_THRESHOLD threshold, float *distance)
{
	return get_parameter(handle, offsetof(struct context, cross_slide), 0, CROSS_SLIDE_THRESHOLD_COUNT, threshold, distance);
}

static void finish(struct context *self, INTERACTION_FLAGS flags);

/* The pointers looked at while filtering is on. */
EXPORT HRESULT WINAPI AddPointerInteractionContext(HINTERACTIONCONTEXT handle, UINT32 pointer)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	for (UINT32 index = 0; index < self->added_count; index++)
		if (self->added[index] == pointer)
			return done(self, S_OK);
	if (self->added_count == POINTERS)
		return done(self, E_OUTOFMEMORY);
	self->added[self->added_count++] = pointer;
	return done(self, S_OK);
}

EXPORT HRESULT WINAPI RemovePointerInteractionContext(HINTERACTIONCONTEXT handle, UINT32 pointer)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	for (UINT32 index = 0; index < self->added_count; index++)
		if (self->added[index] == pointer) {
			self->added[index] = self->added[--self->added_count];
			if (self->pressed && self->pointer == pointer)
				finish(self, INTERACTION_FLAG_END | INTERACTION_FLAG_CANCEL);
			return done(self, S_OK);
		}
	return done(self, E_INVALIDARG);
}

static void emit(struct context *self, INTERACTION_ID id, INTERACTION_FLAGS flags, float x, float y,
	const INTERACTION_ARGUMENTS_MANIPULATION *manipulation, UINT32 taps)
{
	INTERACTION_CONTEXT_OUTPUT output;
	memset(&output, 0, sizeof output);
	output.interactionId = id;
	output.interactionFlags = flags;
	output.inputType = self->type;
	output.x = x;
	output.y = y;
	if (manipulation)
		output.arguments.manipulation = *manipulation;
	else if (id == INTERACTION_ID_TAP)
		output.arguments.tap.count = taps;
	if (self->callback) {
		self->callback(self->data, &output);
	} else if (self->callback2) {
		INTERACTION_CONTEXT_OUTPUT2 output2;
		memset(&output2, 0, sizeof output2);
		output2.interactionId = id;
		output2.interactionFlags = flags;
		output2.inputType = self->type;
		output2.contactCount = output2.currentContactCount = 1;
		output2.x = x;
		output2.y = y;
		memcpy(&output2.arguments, &output.arguments, sizeof output2.arguments);
		self->callback2(self->data, &output2);
	}
}

/* A manipulation by what the pointer moved since it was last seen and since it went down, on the axes configured. */
static void manipulate(struct context *self, INTERACTION_FLAGS flags, float x, float y)
{
	const UINT32 enabled = self->enabled[INTERACTION_ID_MANIPULATION];
	const float along_x = (enabled & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X) ? 1.0f : 0.0f;
	const float along_y = (enabled & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y) ? 1.0f : 0.0f;
	INTERACTION_ARGUMENTS_MANIPULATION manipulation;
	memset(&manipulation, 0, sizeof manipulation);
	manipulation.delta.translationX = (x - self->last_x) * along_x;
	manipulation.delta.translationY = (y - self->last_y) * along_y;
	manipulation.delta.scale = manipulation.cumulative.scale = 1.0f;
	manipulation.cumulative.translationX = (x - self->down_x) * along_x;
	manipulation.cumulative.translationY = (y - self->down_y) * along_y;
	manipulation.railsState = MANIPULATION_RAILS_STATE_FREE;
	emit(self, INTERACTION_ID_MANIPULATION, flags, x, y, &manipulation, 0);
}

/* The press ends: a manipulation under way is ended (or cancelled) where the pointer was last seen. */
static void finish(struct context *self, INTERACTION_FLAGS flags)
{
	if (self->manipulating)
		manipulate(self, flags, self->last_x, self->last_y);
	self->pressed = self->manipulating = FALSE;
}

static BOOL looked_at(struct context *self, UINT32 pointer)
{
	if (!self->filter)
		return TRUE;
	for (UINT32 index = 0; index < self->added_count; index++)
		if (self->added[index] == pointer)
			return TRUE;
	return FALSE;
}

static BOOL close_to(POINT a, POINT b, int across, int down)
{
	return a.x - b.x <= across && b.x - a.x <= across && a.y - b.y <= down && b.y - a.y <= down;
}

/* A tap of the first button, counted as the second of a double tap when those are asked for and it follows the last one in time and
 * place; a secondary tap of the second. */
static void tap(struct context *self, float x, float y)
{
	if (self->button == 2) {
		if (self->enabled[INTERACTION_ID_SECONDARY_TAP] & INTERACTION_CONFIGURATION_FLAG_SECONDARY_TAP)
			emit(self, INTERACTION_ID_SECONDARY_TAP, INTERACTION_FLAG_NONE, x, y, NULL, 0);
		return;
	}
	const UINT32 enabled = self->enabled[INTERACTION_ID_TAP];
	if (!(enabled & INTERACTION_CONFIGURATION_FLAG_TAP))
		return;
	const DWORD now = GetTickCount();
	UINT32 count = 1;
	if ((enabled & INTERACTION_CONFIGURATION_FLAG_TAP_DOUBLE) && self->taps == 1 && now - self->tap_time <= GetDoubleClickTime() &&
		close_to(self->last, self->tap_at, GetSystemMetrics(SM_CXDOUBLECLK) / 2, GetSystemMetrics(SM_CYDOUBLECLK) / 2))
		count = 2;
	self->taps = count == 2 ? 0 : 1;
	self->tap_time = now;
	self->tap_at = self->last;
	emit(self, INTERACTION_ID_TAP, INTERACTION_FLAG_NONE, x, y, NULL, count);
}

/* The wheel scrolls by lines of the configured size, in one manipulation that begins and ends at once. */
static void wheel(struct context *self, const POINTER_INFO *info, float x, float y)
{
	const BOOL across = (info->pointerFlags & POINTER_FLAG_HWHEEL) != 0;
	const UINT32 axis = across ? INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X : INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y;
	if (!(self->enabled[INTERACTION_ID_MANIPULATION] & axis) || self->pressed)
		return;
	const float lines = (float)info->InputData / WHEEL_DELTA;
	self->type = info->pointerType;
	self->down_x = self->last_x = x;
	self->down_y = self->last_y = y;
	if (across)
		manipulate(self, INTERACTION_FLAG_BEGIN | INTERACTION_FLAG_END, x + lines * self->wheel[MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X], y);
	else
		manipulate(self, INTERACTION_FLAG_BEGIN | INTERACTION_FLAG_END, x, y + lines * self->wheel[MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y]);
}

/* One pointer of one frame: a press starts, a move past the drag distance becomes a manipulation, a release is a tap if it did not. */
static void process(struct context *self, const POINTER_INFO *info)
{
	if (!looked_at(self, info->pointerId))
		return;
	const POINT at = info->ptPixelLocation;
	const float x = (float)(self->units ? at.x : info->ptHimetricLocation.x), y = (float)(self->units ? at.y : info->ptHimetricLocation.y);
	if (info->pointerFlags & (POINTER_FLAG_WHEEL | POINTER_FLAG_HWHEEL)) {
		wheel(self, info, x, y);
		return;
	}
	if (!self->pressed) {
		if (!(info->pointerFlags & POINTER_FLAG_DOWN))
			return;
		self->pressed = TRUE;
		self->pointer = info->pointerId;
		self->type = info->pointerType;
		self->button = info->ButtonChangeType == POINTER_CHANGE_SECONDBUTTON_DOWN ||
			(info->ButtonChangeType == POINTER_CHANGE_NONE && (info->pointerFlags & POINTER_FLAG_SECONDBUTTON)) ? 2 : 1;
		self->down = self->last = at;
		self->down_x = self->last_x = x;
		self->down_y = self->last_y = y;
		return;
	}
	if (info->pointerId != self->pointer)
		return;
	if (info->pointerFlags & POINTER_FLAG_CANCELED) {
		finish(self, INTERACTION_FLAG_END | INTERACTION_FLAG_CANCEL);
		return;
	}
	if (!self->manipulating && self->button == 1 && (self->enabled[INTERACTION_ID_MANIPULATION] & INTERACTION_CONFIGURATION_FLAG_MANIPULATION) &&
		!close_to(at, self->down, GetSystemMetrics(SM_CXDRAG), GetSystemMetrics(SM_CYDRAG))) {
		self->manipulating = TRUE;
		manipulate(self, INTERACTION_FLAG_BEGIN, x, y);
	} else if (self->manipulating && (at.x != self->last.x || at.y != self->last.y)) {
		manipulate(self, INTERACTION_FLAG_NONE, x, y);
	}
	if (self->manipulating) {
		self->last_x = x;
		self->last_y = y;
	}
	self->last = at;
	if (info->pointerFlags & POINTER_FLAG_UP) {
		if (!self->manipulating)
			tap(self, x, y);
		finish(self, INTERACTION_FLAG_END);
	}
}

/* The frames come most recent first, as GetPointerFrameInfoHistory gives them; they are looked at in the order they happened. */
EXPORT HRESULT WINAPI ProcessPointerFramesInteractionContext(HINTERACTIONCONTEXT handle, UINT32 entries, UINT32 pointers, const POINTER_INFO *info)
{
	if (!info || !entries || !pointers)
		return E_INVALIDARG;
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	for (UINT32 entry = entries; entry--;)
		for (UINT32 pointer = 0; pointer < pointers; pointer++)
			process(self, &info[(SIZE_T)entry * pointers + pointer]);
	return done(self, S_OK);
}

/* Buffered packets are looked at as they come: a single pointer needs no frame to be complete first. */
EXPORT HRESULT WINAPI BufferPointerPacketsInteractionContext(HINTERACTIONCONTEXT handle, UINT32 entries, const POINTER_INFO *info)
{
	return ProcessPointerFramesInteractionContext(handle, entries, 1, info);
}

EXPORT HRESULT WINAPI ProcessBufferedPacketsInteractionContext(HINTERACTIONCONTEXT handle)
{
	struct context *self = open_context(handle);
	return self ? done(self, S_OK) : E_HANDLE;
}

/* No manipulation carries on by inertia here, so there is never any left to process. */
EXPORT HRESULT WINAPI ProcessInertiaInteractionContext(HINTERACTIONCONTEXT handle)
{
	struct context *self = open_context(handle);
	return self ? done(self, S_OK) : E_HANDLE;
}

/* Reset drops what was under way without a word; Stop ends it, so the program sees the manipulation close. */
EXPORT HRESULT WINAPI ResetInteractionContext(HINTERACTIONCONTEXT handle)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	self->pressed = self->manipulating = FALSE;
	self->taps = 0;
	return done(self, S_OK);
}

EXPORT HRESULT WINAPI StopInteractionContext(HINTERACTIONCONTEXT handle)
{
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	finish(self, INTERACTION_FLAG_END);
	self->taps = 0;
	return done(self, S_OK);
}

EXPORT HRESULT WINAPI GetStateInteractionContext(HINTERACTIONCONTEXT handle, const POINTER_INFO *info, INTERACTION_STATE *state)
{
	if (!state)
		return E_POINTER;
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	*state = self->manipulating ? INTERACTION_STATE_IN_INTERACTION :
		self->taps == 1 && (self->enabled[INTERACTION_ID_TAP] & INTERACTION_CONFIGURATION_FLAG_TAP_DOUBLE) &&
		GetTickCount() - self->tap_time <= GetDoubleClickTime() ? INTERACTION_STATE_POSSIBLE_DOUBLE_TAP : INTERACTION_STATE_IDLE;
	return done(self, S_OK);
}

/* Two calls exported only by number, which DirectManipulation makes. #2500 tells where inertia would leave the context, as a translation
 * and a scale; #2505 the velocity of its pointer over a span of time, which DirectManipulation only writes to its trace. The recogniser
 * here starts no inertia and keeps no history of times, so the context stays where it is, at scale one, and its pointer is still. */
HRESULT WINAPI inertia_end(HINTERACTIONCONTEXT handle, float *transform, UINT_PTR first, UINT_PTR second, UINT_PTR third)
{
	if (!transform)
		return E_POINTER;
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	transform[0] = transform[1] = 0;
	transform[2] = 1;
	return done(self, S_OK);
}

HRESULT WINAPI pointer_velocity(HINTERACTIONCONTEXT handle, UINT32 units, UINT_PTR pointer, UINT_PTR from, UINT_PTR to, float *velocity)
{
	if (!velocity)
		return E_POINTER;
	struct context *self = open_context(handle);
	if (!self)
		return E_HANDLE;
	velocity[0] = velocity[1] = 0;
	return done(self, S_OK);
}
