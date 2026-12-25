/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the filters that give one stream to several others. One has a new pin whenever the last is connected, the other
 * one pin for what is kept and one for what is shown. Each pin has a thread, as a renderer may hold its sample while others need theirs. */
#include "qcap.h"

typedef enum { SAMPLE, SEGMENT, ENDED } what;

typedef struct entry {
	struct entry *next;
	what what;
	IMediaSample *sample;
} entry;

typedef struct {
	pin pin;
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE changed;
	entry *first, **last;
	HANDLE thread;
	BOOL busy, leaving, refused;
	/* The samples lose their times, so that they are shown at once. */
	BOOL shows;
} output;

typedef struct {
	filter filter;
	BOOL smart;
} tee;

static output *output_at(filter *self, ULONG index) { return (output *)self->pins[index + 1]; }
static ULONG outputs(const filter *self) { return self->count - 1; }

/* ---- the thread of an output ---- */

/* The sample of a preview, in a buffer of its own as the other output keeps the times. */
static HRESULT show(output *self, IMediaSample *sample)
{
	const LONG size = IMediaSample_GetActualDataLength(sample);
	BYTE *from, *to;
	IMediaSample *copy;
	HRESULT status = take_buffer(&self->pin, &copy);
	if (FAILED(status))
		return status;
	status = VFW_E_BUFFER_OVERFLOW;
	if (IMediaSample_GetSize(copy) >= size && SUCCEEDED(status = IMediaSample_GetPointer(sample, &from)) && SUCCEEDED(status = IMediaSample_GetPointer(copy, &to))) {
		memcpy(to, from, size);
		IMediaSample_SetActualDataLength(copy, size);
		IMediaSample_SetSyncPoint(copy, IMediaSample_IsSyncPoint(sample) == S_OK);
		status = deliver(&self->pin, copy);
	}
	IMediaSample_Release(copy);
	return status;
}

static void free_entry(entry *gone)
{
	if (gone->sample)
		IMediaSample_Release(gone->sample);
	LocalFree(gone);
}

static void drop_all(output *self)
{
	while (self->first) {
		entry *const gone = self->first;
		self->first = gone->next;
		free_entry(gone);
	}
	self->last = &self->first;
}

static DWORD WINAPI pass_on(void *argument)
{
	output *const self = argument;
	const pin *const input = self->pin.owner->pins[0];
	EnterCriticalSection(&self->lock);
	for (;;) {
		entry *const now = self->first;
		HRESULT status = S_OK;
		if (self->leaving)
			break;
		if (!now) {
			SleepConditionVariableCS(&self->changed, &self->lock, INFINITE);
			continue;
		}
		if (!(self->first = now->next))
			self->last = &self->first;
		self->busy = TRUE;
		const BOOL refused = self->refused;
		LeaveCriticalSection(&self->lock);
		if (now->what == ENDED)
			deliver_end(&self->pin);
		else if (now->what == SEGMENT)
			deliver_segment(&self->pin, input->start, input->stop, input->rate);
		else if (!refused)
			status = self->shows ? show(self, now->sample) : deliver(&self->pin, now->sample);
		free_entry(now);
		EnterCriticalSection(&self->lock);
		self->busy = FALSE;
		if (status != S_OK)
			self->refused = TRUE;
		WakeAllConditionVariable(&self->changed);
	}
	LeaveCriticalSection(&self->lock);
	return 0;
}

static HRESULT hand(output *self, what kind, IMediaSample *sample)
{
	HRESULT status = S_FALSE;
	entry *const made = LocalAlloc(LPTR, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->what = kind;
	EnterCriticalSection(&self->lock);
	if (self->thread && !self->leaving && !(self->refused && kind == SAMPLE)) {
		if ((made->sample = sample))
			IMediaSample_AddRef(sample);
		*self->last = made;
		self->last = &made->next;
		WakeAllConditionVariable(&self->changed);
		status = S_OK;
	}
	LeaveCriticalSection(&self->lock);
	if (status != S_OK)
		LocalFree(made);
	return status;
}

/* ---- the input ---- */

static BOOL input_accepts(pin *self, const AM_MEDIA_TYPE *type) { return (void)self, !same(&type->majortype, &GUID_NULL); }

/* The stream goes on while one output takes it. */
static HRESULT hand_all(filter *self, what kind, IMediaSample *sample)
{
	HRESULT status = S_FALSE;
	for (ULONG index = 0; index < outputs(self); ++index)
		if (output_at(self, index)->pin.peer && hand(output_at(self, index), kind, sample) == S_OK)
			status = S_OK;
	return status;
}

static HRESULT input_receive(pin *self, IMediaSample *sample) { return hand_all(self->owner, SAMPLE, sample); }
static HRESULT input_ended(pin *self) { return hand_all(self->owner, ENDED, NULL), S_OK; }
static void input_segment(pin *self) { hand_all(self->owner, SEGMENT, NULL); }

static void input_flush(pin *self, BOOL begins)
{
	for (ULONG index = 0; index < outputs(self->owner); ++index) {
		output *const to = output_at(self->owner, index);
		if (!begins) {
			EnterCriticalSection(&to->lock);
			while (to->busy)
				SleepConditionVariableCS(&to->changed, &to->lock, INFINITE);
			to->refused = FALSE;
			LeaveCriticalSection(&to->lock);
		}
		deliver_flush(&to->pin, begins);
		if (begins) {
			EnterCriticalSection(&to->lock);
			drop_all(to);
			LeaveCriticalSection(&to->lock);
		}
	}
}

/* Without an input there is no type for the outputs. */
static void input_left(pin *self)
{
	for (ULONG index = 0; index < outputs(self->owner); ++index) {
		IPin *const peer = output_at(self->owner, index)->pin.peer;
		if (!peer)
			continue;
		IPin_AddRef(peer);
		IPin_Disconnect(peer);
		IPin_Disconnect(&output_at(self->owner, index)->pin.face);
		IPin_Release(peer);
	}
}

/* ---- the outputs ---- */

static HRESULT output_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	const pin *const input = self->owner->pins[0];
	return !input->peer ? VFW_E_NOT_CONNECTED : index ? VFW_S_NO_MORE_ITEMS : copy_type(out, &input->type);
}

static BOOL output_accepts(pin *self, const AM_MEDIA_TYPE *type)
{
	const pin *const input = self->owner->pins[0];
	return input->peer && same_type(type, &input->type);
}

static void output_buffers(pin *self, ALLOCATOR_PROPERTIES *wanted)
{
	const pin *const input = self->owner->pins[0];
	if (!input->allocator || FAILED(IMemAllocator_GetProperties(input->allocator, wanted)))
		*wanted = (ALLOCATOR_PROPERTIES){1, max(input->type.lSampleSize, 1), 1, 0};
}

static pin *add_output(filter *self);
static HRESULT output_joined(pin *self)
{
	filter *const owner = self->owner;
	if (((tee *)owner)->smart)
		return S_OK;
	for (ULONG index = 0; index < outputs(owner); ++index)
		if (!output_at(owner, index)->pin.peer)
			return S_OK;
	return add_output(owner) ? S_OK : E_OUTOFMEMORY;
}

static const pin_class input_class = {.accepts = input_accepts, .receive = input_receive, .ended = input_ended, .flush = input_flush, .segment = input_segment, .left = input_left};
static const pin_class output_class = {.accepts = output_accepts, .offer = output_offer, .buffers = output_buffers, .joined = output_joined};

static pin *add_output(filter *self)
{
	const ULONG number = outputs(self);
	const BOOL smart = ((tee *)self)->smart;
	WCHAR name[16];
	wsprintfW(name, smart ? number ? L"Preview" : L"Capture" : L"Output%lu", number + 1);
	output *const made = (output *)add_pin(self, sizeof *made, PINDIR_OUTPUT, name, &output_class);
	if (!made)
		return NULL;
	InitializeCriticalSection(&made->lock);
	InitializeConditionVariable(&made->changed);
	made->last = &made->first;
	made->shows = smart && number;
	return &made->pin;
}

/* ---- the filter ---- */

static HRESULT tee_stop(filter *self)
{
	for (ULONG index = 0; index < outputs(self); ++index) {
		output *const to = output_at(self, index);
		if (!to->thread)
			continue;
		EnterCriticalSection(&to->lock);
		to->leaving = TRUE;
		WakeAllConditionVariable(&to->changed);
		LeaveCriticalSection(&to->lock);
		if (to->pin.allocator)
			IMemAllocator_Decommit(to->pin.allocator);
		WaitForSingleObject(to->thread, INFINITE);
		CloseHandle(to->thread);
		to->thread = NULL;
		drop_all(to);
	}
	return S_OK;
}

static HRESULT tee_pause(filter *self)
{
	self->pins[0]->ended = FALSE;
	for (ULONG index = 0; index < outputs(self); ++index) {
		output *const to = output_at(self, index);
		if (!to->pin.peer)
			continue;
		to->leaving = to->refused = to->busy = FALSE;
		if (to->shows && to->pin.allocator)
			IMemAllocator_Commit(to->pin.allocator);
		if (!(to->thread = CreateThread(NULL, 0, pass_on, to, 0, NULL))) {
			tee_stop(self);
			return E_OUTOFMEMORY;
		}
	}
	return S_OK;
}

static void tee_destroy(filter *self)
{
	for (ULONG index = 0; index < outputs(self); ++index)
		DeleteCriticalSection(&output_at(self, index)->lock);
}

static const filter_class tee_class = {.pause = tee_pause, .stop = tee_stop, .destroy = tee_destroy};

HRESULT new_tee(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	tee *const made = (tee *)make_filter(sizeof *made, identity, &tee_class);
	(void)outer;
	if (!made)
		return E_OUTOFMEMORY;
	made->smart = same(identity, &CLSID_SmartTee);
	if (add_pin(&made->filter, sizeof(pin), PINDIR_INPUT, L"Input", &input_class) && add_output(&made->filter) && made->smart)
		add_output(&made->filter);
	return hand_over(&made->filter, iid, out);
}
