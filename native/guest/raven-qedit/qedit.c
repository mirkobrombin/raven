/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qedit component: the filter that hands the samples passing through it to the program, and the renderer that shows nothing. */
#include "qedit.h"

/* ---- the sample grabber ---- */

enum { WITH_SAMPLES, WITH_BUFFERS };

typedef struct {
	filter filter;
	ISampleGrabber grab;
	IUnknown *seeking;
	/* Held for what follows; the callback is called without it. */
	CRITICAL_SECTION lock;
	AM_MEDIA_TYPE wanted;
	ISampleGrabberCB *callback;
	LONG which;
	BOOL once, keeps, done;
	BYTE *kept;
	LONG size, room;
} grabber;

static ULONG reference_grabber(grabber *self) { return reference_filter(&self->filter); }
static ULONG release_grabber(grabber *self) { return release_filter(&self->filter); }
static HRESULT query_grabber(grabber *self, REFIID iid, void **out) { return query_filter(&self->filter, iid, out); }
static grabber *grabber_of(const pin *self) { return (grabber *)self->owner; }

FACE_OF(grabber, ISampleGrabber, grab, query_grabber, reference_grabber, release_grabber)

static HRESULT WINAPI grab_once(ISampleGrabber *self, BOOL once) { return of_grab(self)->once = once, S_OK; }
static HRESULT WINAPI grab_keep(ISampleGrabber *self, BOOL keeps) { return of_grab(self)->keeps = keeps, S_OK; }

static HRESULT WINAPI grab_set_type(ISampleGrabber *self, const AM_MEDIA_TYPE *type)
{
	grabber *const mine = of_grab(self);
	AM_MEDIA_TYPE copy = {0};
	HRESULT status = type ? copy_type(&copy, type) : S_OK;
	if (FAILED(status))
		return status;
	EnterCriticalSection(&mine->lock);
	clear_type(&mine->wanted);
	mine->wanted = copy;
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}

static HRESULT WINAPI grab_type(ISampleGrabber *self, AM_MEDIA_TYPE *out)
{
	const pin *const input = of_grab(self)->filter.pins[0];
	return !out ? E_POINTER : input->peer ? copy_type(out, &input->type) : VFW_E_NOT_CONNECTED;
}

static HRESULT WINAPI grab_buffer(ISampleGrabber *self, LONG *size, LONG *out)
{
	grabber *const mine = of_grab(self);
	HRESULT status = S_OK;
	if (!size)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	if (!mine->keeps)
		status = E_INVALIDARG;
	else if (!mine->kept)
		status = VFW_E_WRONG_STATE;
	else if (out && *size < mine->size)
		status = E_OUTOFMEMORY;
	else if (out)
		memcpy(out, mine->kept, mine->size);
	if (status != E_INVALIDARG && status != VFW_E_WRONG_STATE)
		*size = mine->size;
	LeaveCriticalSection(&mine->lock);
	return status;
}

static HRESULT WINAPI grab_sample(ISampleGrabber *self, IMediaSample **out) { return (void)self, out ? (*out = NULL, E_NOTIMPL) : E_POINTER; }

static HRESULT WINAPI grab_callback(ISampleGrabber *self, ISampleGrabberCB *callback, LONG which)
{
	grabber *const mine = of_grab(self);
	ISampleGrabberCB *old;
	if (callback && which != WITH_SAMPLES && which != WITH_BUFFERS)
		return E_INVALIDARG;
	if (callback)
		ISampleGrabberCB_AddRef(callback);
	EnterCriticalSection(&mine->lock);
	old = mine->callback;
	mine->callback = callback;
	mine->which = which;
	LeaveCriticalSection(&mine->lock);
	if (old)
		ISampleGrabberCB_Release(old);
	return S_OK;
}

static ISampleGrabberVtbl grab_table = {grab_query, grab_reference, grab_release, grab_once, grab_set_type, grab_type, grab_keep, grab_buffer, grab_sample,
	grab_callback};

/* ---- what passes through ---- */

static void keep(grabber *self, const BYTE *bytes, LONG size)
{
	EnterCriticalSection(&self->lock);
	if (self->room < size) {
		LocalFree(self->kept);
		self->kept = LocalAlloc(LMEM_FIXED, size);
		self->room = self->kept ? size : 0;
	}
	if (self->kept) {
		memcpy(self->kept, bytes, size);
		self->size = size;
	}
	LeaveCriticalSection(&self->lock);
}

static void call_back(grabber *self, const pin *input, IMediaSample *sample, BYTE *bytes, LONG size)
{
	ISampleGrabberCB *callback;
	REFERENCE_TIME start = 0, stop;
	double time;
	LONG which;
	EnterCriticalSection(&self->lock);
	if ((callback = self->callback))
		ISampleGrabberCB_AddRef(callback);
	which = self->which;
	LeaveCriticalSection(&self->lock);
	if (!callback)
		return;
	/* The program hears the time in the media, not since the last seek. */
	IMediaSample_GetTime(sample, &start, &stop);
	time = (start * input->rate + input->start) / 10000000.0;
	if (which == WITH_SAMPLES)
		ISampleGrabberCB_SampleCB(callback, time, sample);
	else
		ISampleGrabberCB_BufferCB(callback, time, bytes, size);
	ISampleGrabberCB_Release(callback);
}

static HRESULT grabber_receive(pin *self, IMediaSample *sample)
{
	grabber *const mine = grabber_of(self);
	pin *const next = mine->filter.pins[1];
	const LONG size = IMediaSample_GetActualDataLength(sample);
	BYTE *bytes;
	HRESULT status;
	if (mine->done)
		return S_FALSE;
	if (FAILED(status = IMediaSample_GetPointer(sample, &bytes)))
		return status;
	if (mine->keeps)
		keep(mine, bytes, size);
	call_back(mine, self, sample, bytes, size);
	if (next->peer && (status = deliver(next, sample)) != S_OK)
		return status;
	if (!mine->once)
		return S_OK;
	/* One sample was asked for, so this was the end. */
	mine->done = TRUE;
	deliver_end(next);
	return S_FALSE;
}

static HRESULT grabber_ended(pin *self)
{
	if (!grabber_of(self)->done)
		deliver_end(self->owner->pins[1]);
	return S_OK;
}

static void grabber_flush(pin *self, BOOL begins)
{
	grabber_of(self)->done = FALSE;
	deliver_flush(self->owner->pins[1], begins);
}

static void grabber_segment(pin *self) { deliver_segment(self->owner->pins[1], self->start, self->stop, self->rate); }

/* ---- pins ---- */

static BOOL input_accepts(pin *self, const AM_MEDIA_TYPE *type) { return fits_type(type, &grabber_of(self)->wanted); }

/* What goes in comes out, so the output has a type once the input has one. */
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

/* The samples stay in the buffers of the filter above. */
static void output_buffers(pin *self, ALLOCATOR_PROPERTIES *wanted)
{
	const pin *const input = self->owner->pins[0];
	if (!input->allocator || FAILED(IMemAllocator_GetProperties(input->allocator, wanted)))
		*wanted = (ALLOCATOR_PROPERTIES){1, max(input->type.lSampleSize, 1), 1, 0};
}

static HRESULT output_query(pin *self, REFIID iid, void **out)
{
	return same(iid, &IID_IMediaSeeking) || same(iid, &IID_IMediaPosition) ? IUnknown_QueryInterface(grabber_of(self)->seeking, iid, out) : E_NOINTERFACE;
}

static const pin_class input_class = {.accepts = input_accepts, .receive = grabber_receive, .ended = grabber_ended, .flush = grabber_flush,
	.segment = grabber_segment};
static const pin_class output_class = {.accepts = output_accepts, .offer = output_offer, .buffers = output_buffers, .query = output_query};

/* ---- the filter ---- */

static HRESULT grabber_query(filter *self, REFIID iid, void **out)
{
	if (!same(iid, &IID_ISampleGrabber))
		return E_NOINTERFACE;
	*out = &((grabber *)self)->grab;
	reference_filter(self);
	return S_OK;
}

static HRESULT grabber_pause(filter *self)
{
	((grabber *)self)->done = FALSE;
	self->pins[0]->ended = FALSE;
	return S_OK;
}

static void grabber_destroy(filter *self)
{
	grabber *const mine = (grabber *)self;
	if (mine->callback)
		ISampleGrabberCB_Release(mine->callback);
	if (mine->seeking)
		IUnknown_Release(mine->seeking);
	clear_type(&mine->wanted);
	LocalFree(mine->kept);
	DeleteCriticalSection(&mine->lock);
}

static const filter_class grabber_class = {.pause = grabber_pause, .query = grabber_query, .destroy = grabber_destroy};

HRESULT new_grabber(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	grabber *const made = (grabber *)make_filter(sizeof *made, identity, &grabber_class);
	pin *input;
	(void)outer;
	if (!made)
		return E_OUTOFMEMORY;
	made->grab.lpVtbl = &grab_table;
	InitializeCriticalSection(&made->lock);
	input = add_pin(&made->filter, sizeof *input, PINDIR_INPUT, L"In", &input_class);
	if (input && add_pin(&made->filter, sizeof *input, PINDIR_OUTPUT, L"Out", &output_class))
		make_pass_through((IUnknown *)&made->filter.pins[1]->face, &input->face, &made->seeking);
	return hand_over(&made->filter, iid, out);
}

/* ---- the renderer that shows nothing ---- */

typedef struct {
	filter filter;
	IAMFilterMiscFlags flags;
	IUnknown *seeking;
	pacer pace;
} sink;

static ULONG reference_sink(sink *self) { return reference_filter(&self->filter); }
static ULONG release_sink(sink *self) { return release_filter(&self->filter); }
static HRESULT query_sink(sink *self, REFIID iid, void **out) { return query_filter(&self->filter, iid, out); }

FACE_OF(sink, IAMFilterMiscFlags, flags, query_sink, reference_sink, release_sink)
static ULONG WINAPI flags_get(IAMFilterMiscFlags *self) { return (void)self, AM_FILTER_MISC_FLAGS_IS_RENDERER; }
static IAMFilterMiscFlagsVtbl flags_table = {flags_query, flags_reference, flags_release, flags_get};

static BOOL sink_accepts(pin *self, const AM_MEDIA_TYPE *type) { return (void)self, (void)type, TRUE; }

static HRESULT sink_receive(pin *self, IMediaSample *sample)
{
	pacer *const pace = &((sink *)self->owner)->pace;
	REFERENCE_TIME start = 0, stop = pace->until;
	IMediaSample_GetTime(sample, &start, &stop);
	pace->until = stop;
	SetEvent(pace->ready);
	return wait_pace(pace, self, start);
}

static HRESULT sink_ended(pin *self) { return end_pace(&((sink *)self->owner)->pace, self), S_OK; }
static void sink_flush(pin *self, BOOL begins) { flush_pace(&((sink *)self->owner)->pace, begins); }
static const pin_class sink_pin = {.accepts = sink_accepts, .receive = sink_receive, .ended = sink_ended, .flush = sink_flush};

static HRESULT sink_pause(filter *self) { return begin_pace(&((sink *)self)->pace, self->pins[0]), S_OK; }
static HRESULT sink_change(filter *self) { return change_pace(&((sink *)self)->pace), S_OK; }
static HRESULT sink_run(filter *self, REFERENCE_TIME start) { return (void)start, sink_change(self); }
static HRESULT sink_settled(filter *self, DWORD timeout) { return settle_pace(&((sink *)self)->pace, timeout); }

static HRESULT sink_query(filter *self, REFIID iid, void **out)
{
	sink *const mine = (sink *)self;
	if (!same(iid, &IID_IAMFilterMiscFlags))
		return same(iid, &IID_IMediaSeeking) || same(iid, &IID_IMediaPosition) ? IUnknown_QueryInterface(mine->seeking, iid, out) : E_NOINTERFACE;
	*out = &mine->flags;
	reference_filter(self);
	return S_OK;
}

static void sink_destroy(filter *self)
{
	sink *const mine = (sink *)self;
	if (mine->seeking)
		IUnknown_Release(mine->seeking);
	close_pacer(&mine->pace);
}

static const filter_class sink_class = {.pause = sink_pause, .run = sink_run, .hold = sink_change, .stop = sink_change, .settled = sink_settled,
	.query = sink_query, .destroy = sink_destroy};

HRESULT new_sink(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	sink *const made = (sink *)make_filter(sizeof *made, identity, &sink_class);
	pin *input;
	(void)outer;
	if (!made)
		return E_OUTOFMEMORY;
	made->flags.lpVtbl = &flags_table;
	open_pacer(&made->pace, &made->filter);
	if ((input = add_pin(&made->filter, sizeof *input, PINDIR_INPUT, L"In", &sink_pin)))
		make_pass_through((IUnknown *)&made->filter.face, &input->face, &made->seeking);
	return hand_over(&made->filter, iid, out);
}

/* ---- exports ---- */

static const class_entry classes[] = {{&CLSID_SampleGrabber, new_grabber, FALSE}, {&CLSID_NullRenderer, new_sink, FALSE},
	{&CLSID_MediaDet, new_detector, FALSE}};

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID identity, REFIID iid, void **out) { return give_class(classes, ARRAYSIZE(classes), identity, iid, out); }
EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
EXPORT HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
EXPORT HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
