/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what every pin does, and the lists of pins and types. */
#include "quartz.h"

/* ---- lists ---- */

/* The pins of a filter or the types of a pin; a filter whose pins have changed makes its lists out of date. */
typedef struct {
	union {
		IEnumPins pins;
		IEnumMediaTypes types;
	} face;
	LONG references;
	filter *owner;
	pin *of;
	ULONG at, version;
} list;

static HRESULT make_list(filter *owner, pin *of, ULONG at, void **out);

static ULONG WINAPI list_reference(void *self) { return InterlockedIncrement(&((list *)self)->references); }

static ULONG WINAPI list_release(void *self)
{
	list *const mine = self;
	const ULONG left = InterlockedDecrement(&mine->references);
	if (!left) {
		release_filter(mine->owner);
		LocalFree(mine);
	}
	return left;
}

static HRESULT query_list(void *self, REFIID iid, REFIID own, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, own) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	list_reference(self);
	return S_OK;
}

static HRESULT WINAPI pins_query(IEnumPins *self, REFIID iid, void **out) { return query_list(self, iid, &IID_IEnumPins, out); }
static HRESULT WINAPI types_query(IEnumMediaTypes *self, REFIID iid, void **out) { return query_list(self, iid, &IID_IEnumMediaTypes, out); }

static HRESULT WINAPI pins_next(IEnumPins *self, ULONG wanted, IPin **out, ULONG *given)
{
	list *const mine = (list *)self;
	HRESULT status = S_OK;
	ULONG count = 0;
	if (!out || (wanted > 1 && !given))
		return out ? E_INVALIDARG : E_POINTER;
	EnterCriticalSection(&mine->owner->lock);
	if (mine->version != mine->owner->version)
		status = VFW_E_ENUM_OUT_OF_SYNC;
	else
		for (; count < wanted && mine->at < mine->owner->count; ++count) {
			out[count] = &mine->owner->pins[mine->at++]->face;
			IPin_AddRef(out[count]);
		}
	LeaveCriticalSection(&mine->owner->lock);
	if (given)
		*given = count;
	return FAILED(status) ? status : count == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI pins_skip(IEnumPins *self, ULONG count)
{
	list *const mine = (list *)self;
	if (mine->version != mine->owner->version)
		return VFW_E_ENUM_OUT_OF_SYNC;
	if (count > mine->owner->count - mine->at)
		return S_FALSE;
	mine->at += count;
	return S_OK;
}

static HRESULT WINAPI pins_reset(IEnumPins *self)
{
	list *const mine = (list *)self;
	mine->at = 0;
	mine->version = mine->owner->version;
	return S_OK;
}

static HRESULT WINAPI pins_clone(IEnumPins *self, IEnumPins **out)
{
	const list *const mine = (const list *)self;
	return out ? make_list(mine->owner, NULL, mine->at, (void **)out) : E_POINTER;
}

static HRESULT offered(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	memset(out, 0, sizeof *out);
	return self->class->offer ? self->class->offer(self, index, out) : VFW_S_NO_MORE_ITEMS;
}

static HRESULT WINAPI types_next(IEnumMediaTypes *self, ULONG wanted, AM_MEDIA_TYPE **out, ULONG *given)
{
	list *const mine = (list *)self;
	ULONG count = 0;
	if (!out || (wanted > 1 && !given))
		return out ? E_INVALIDARG : E_POINTER;
	for (; count < wanted; ++count) {
		AM_MEDIA_TYPE type;
		if (offered(mine->of, mine->at, &type) != S_OK || !(out[count] = CoTaskMemAlloc(sizeof type)))
			break;
		*out[count] = type;
		++mine->at;
	}
	if (given)
		*given = count;
	return count == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI types_skip(IEnumMediaTypes *self, ULONG count)
{
	list *const mine = (list *)self;
	for (; count; --count, ++mine->at) {
		AM_MEDIA_TYPE type;
		if (offered(mine->of, mine->at, &type) != S_OK)
			return S_FALSE;
		clear_type(&type);
	}
	return S_OK;
}

static HRESULT WINAPI types_reset(IEnumMediaTypes *self)
{
	((list *)self)->at = 0;
	return S_OK;
}

static HRESULT WINAPI types_clone(IEnumMediaTypes *self, IEnumMediaTypes **out)
{
	const list *const mine = (const list *)self;
	return out ? make_list(mine->owner, mine->of, mine->at, (void **)out) : E_POINTER;
}

static IEnumPinsVtbl pins_table = {pins_query, (void *)list_reference, (void *)list_release, pins_next, pins_skip, pins_reset, pins_clone};
static IEnumMediaTypesVtbl types_table = {types_query, (void *)list_reference, (void *)list_release, types_next, types_skip, types_reset, types_clone};

static HRESULT make_list(filter *owner, pin *of, ULONG at, void **out)
{
	list *const made = LocalAlloc(LPTR, sizeof *made);
	*out = made;
	if (!made)
		return E_OUTOFMEMORY;
	if (of)
		made->face.types.lpVtbl = &types_table;
	else
		made->face.pins.lpVtbl = &pins_table;
	made->references = 1;
	made->owner = owner;
	made->of = of;
	made->at = at;
	made->version = owner->version;
	reference_filter(owner);
	return S_OK;
}

HRESULT list_pins(filter *owner, IEnumPins **out) { return make_list(owner, NULL, 0, (void **)out); }

/* ---- identity ---- */

/* A pin lives as long as its filter, which counts the references to both. */
static ULONG reference_pin(pin *self) { return reference_filter(self->owner); }
static ULONG release_pin(pin *self) { return release_filter(self->owner); }

FACE_OF(pin, IPin, face, query_pin, reference_pin, release_pin)
FACE_OF(pin, IMemInputPin, input, query_pin, reference_pin, release_pin)
FACE_OF(pin, IQualityControl, quality, query_pin, reference_pin, release_pin)

HRESULT query_pin(pin *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IPin))
		*out = &self->face;
	else if (same(iid, &IID_IMemInputPin) && self->direction == PINDIR_INPUT && self->class->receive)
		*out = &self->input;
	else if (same(iid, &IID_IQualityControl))
		*out = &self->quality;
	else
		return self->class->query ? self->class->query(self, iid, out) : E_NOINTERFACE;
	reference_pin(self);
	return S_OK;
}

/* ---- connecting ---- */

static void leave(pin *self)
{
	if (self->class->left)
		self->class->left(self);
	if (self->receiver)
		IMemInputPin_Release(self->receiver);
	if (self->allocator)
		IMemAllocator_Release(self->allocator);
	if (self->peer)
		IPin_Release(self->peer);
	self->receiver = NULL;
	self->allocator = NULL;
	self->peer = NULL;
	clear_type(&self->type);
}

static HRESULT join(pin *self, IPin *peer, const AM_MEDIA_TYPE *type)
{
	HRESULT status = copy_type(&self->type, type);
	if (FAILED(status))
		return status;
	self->peer = peer;
	IPin_AddRef(peer);
	if (self->class->joined && FAILED(status = self->class->joined(self)))
		leave(self);
	return status;
}

static HRESULT fit_allocator(pin *self, IMemAllocator *allocator)
{
	ALLOCATOR_PROPERTIES wanted = {0}, actual;
	HRESULT status;
	if (FAILED(IMemInputPin_GetAllocatorRequirements(self->receiver, &wanted)))
		memset(&wanted, 0, sizeof wanted);
	self->class->buffers(self, &wanted);
	if (!wanted.cbAlign)
		wanted.cbAlign = 1;
	if (FAILED(status = IMemAllocator_SetProperties(allocator, &wanted, &actual)))
		return status;
	return actual.cBuffers && actual.cbBuffer >= wanted.cbBuffer ? IMemInputPin_NotifyAllocator(self->receiver, allocator, self->class->keeps) : E_FAIL;
}

/* The pin that receives may bring the allocator; ours is the other choice. */
static HRESULT agree_on_buffers(pin *self)
{
	IMemAllocator *allocator;
	HRESULT status = IPin_QueryInterface(self->peer, &IID_IMemInputPin, (void **)&self->receiver);
	if (FAILED(status))
		return VFW_E_NO_TRANSPORT;
	if (SUCCEEDED(IMemInputPin_GetAllocator(self->receiver, &allocator))) {
		if (SUCCEEDED(status = fit_allocator(self, allocator))) {
			self->allocator = allocator;
			return S_OK;
		}
		IMemAllocator_Release(allocator);
	}
	if (FAILED(status = make_allocator(&allocator)))
		return status;
	if (SUCCEEDED(status = fit_allocator(self, allocator)))
		self->allocator = allocator;
	else
		IMemAllocator_Release(allocator);
	return status;
}

static HRESULT refusal(pin *self, const AM_MEDIA_TYPE *type)
{
	const HRESULT status = self->class->refuses ? self->class->refuses(self, type) : VFW_E_TYPE_NOT_ACCEPTED;
	return FAILED(status) ? status : VFW_E_TYPE_NOT_ACCEPTED;
}

static HRESULT connect_as(pin *self, IPin *peer, const AM_MEDIA_TYPE *type)
{
	HRESULT status;
	if (!self->class->accepts(self, type))
		return refusal(self, type);
	if (FAILED(status = join(self, peer, type)))
		return status;
	if (SUCCEEDED(status = IPin_ReceiveConnection(peer, &self->face, type))) {
		status = !self->class->pulled ? agree_on_buffers(self) : self->class->reached ? self->class->reached(self) : S_OK;
		if (SUCCEEDED(status))
			return S_OK;
		IPin_Disconnect(peer);
	}
	leave(self);
	return status;
}

static BOOL whole_type(const AM_MEDIA_TYPE *type)
{
	return type && !same(&type->majortype, &GUID_NULL) && !same(&type->subtype, &GUID_NULL) && !same(&type->formattype, &GUID_NULL);
}

static HRESULT connect_any(pin *self, IPin *peer, const AM_MEDIA_TYPE *wanted)
{
	HRESULT status = VFW_E_NO_ACCEPTABLE_TYPES;
	IEnumMediaTypes *offers;
	AM_MEDIA_TYPE type, *offer;
	ULONG index;
	for (index = 0; offered(self, index, &type) == S_OK; ++index) {
		const HRESULT tried = fits_type(&type, wanted) ? connect_as(self, peer, &type) : VFW_E_TYPE_NOT_ACCEPTED;
		clear_type(&type);
		if (SUCCEEDED(tried))
			return tried;
		if (tried != E_FAIL && tried != E_INVALIDARG && tried != VFW_E_TYPE_NOT_ACCEPTED)
			status = tried;
	}
	if (FAILED(IPin_EnumMediaTypes(peer, &offers)))
		return status;
	while (IEnumMediaTypes_Next(offers, 1, &offer, NULL) == S_OK) {
		const HRESULT tried = whole_type(offer) && fits_type(offer, wanted) ? connect_as(self, peer, offer) : VFW_E_TYPE_NOT_ACCEPTED;
		delete_type(offer);
		if (SUCCEEDED(tried)) {
			status = tried;
			break;
		}
	}
	IEnumMediaTypes_Release(offers);
	return status;
}

static HRESULT WINAPI face_connect(IPin *self, IPin *peer, const AM_MEDIA_TYPE *type)
{
	pin *const mine = of_face(self);
	HRESULT status;
	PIN_DIRECTION direction;
	if (!peer)
		return E_POINTER;
	if (mine->direction != PINDIR_OUTPUT)
		return E_UNEXPECTED;
	if (FAILED(status = IPin_QueryDirection(peer, &direction)))
		return status;
	if (direction != PINDIR_INPUT)
		return VFW_E_INVALID_DIRECTION;
	EnterCriticalSection(&mine->owner->lock);
	if (mine->owner->state != State_Stopped)
		status = VFW_E_NOT_STOPPED;
	else if (mine->peer)
		status = VFW_E_ALREADY_CONNECTED;
	else
		status = whole_type(type) ? connect_as(mine, peer, type) : connect_any(mine, peer, type);
	LeaveCriticalSection(&mine->owner->lock);
	return status;
}

static HRESULT WINAPI face_receive(IPin *self, IPin *peer, const AM_MEDIA_TYPE *type)
{
	pin *const mine = of_face(self);
	HRESULT status;
	if (!peer || !type)
		return E_POINTER;
	if (mine->direction != PINDIR_INPUT)
		return E_UNEXPECTED;
	EnterCriticalSection(&mine->owner->lock);
	if (mine->owner->state != State_Stopped)
		status = VFW_E_NOT_STOPPED;
	else if (mine->peer)
		status = VFW_E_ALREADY_CONNECTED;
	else if (!mine->class->accepts(mine, type))
		status = refusal(mine, type);
	else {
		mine->flushing = mine->ended = FALSE;
		status = join(mine, peer, type);
	}
	LeaveCriticalSection(&mine->owner->lock);
	return status;
}

static HRESULT WINAPI face_disconnect(IPin *self)
{
	pin *const mine = of_face(self);
	HRESULT status = S_OK;
	EnterCriticalSection(&mine->owner->lock);
	if (mine->owner->state != State_Stopped)
		status = VFW_E_NOT_STOPPED;
	else if (!mine->peer)
		status = S_FALSE;
	else
		leave(mine);
	LeaveCriticalSection(&mine->owner->lock);
	return status;
}

static HRESULT WINAPI face_connected(IPin *self, IPin **out)
{
	pin *const mine = of_face(self);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&mine->owner->lock);
	if ((*out = mine->peer))
		IPin_AddRef(*out);
	LeaveCriticalSection(&mine->owner->lock);
	return *out ? S_OK : VFW_E_NOT_CONNECTED;
}

static HRESULT WINAPI face_type(IPin *self, AM_MEDIA_TYPE *out)
{
	pin *const mine = of_face(self);
	HRESULT status = VFW_E_NOT_CONNECTED;
	if (!out)
		return E_POINTER;
	memset(out, 0, sizeof *out);
	EnterCriticalSection(&mine->owner->lock);
	if (mine->peer)
		status = copy_type(out, &mine->type);
	LeaveCriticalSection(&mine->owner->lock);
	return status;
}

/* ---- what a pin is ---- */

static HRESULT WINAPI face_info(IPin *self, PIN_INFO *out)
{
	pin *const mine = of_face(self);
	if (!out)
		return E_POINTER;
	out->pFilter = &mine->owner->face;
	reference_filter(mine->owner);
	out->dir = mine->direction;
	lstrcpynW(out->achName, mine->name, ARRAYSIZE(out->achName));
	return S_OK;
}

static HRESULT WINAPI face_direction(IPin *self, PIN_DIRECTION *out)
{
	return out ? (*out = of_face(self)->direction, S_OK) : E_POINTER;
}

static HRESULT WINAPI face_id(IPin *self, WCHAR **out)
{
	const pin *const mine = of_face(self);
	const WCHAR *const name = mine->id ? mine->id : mine->name;
	const SIZE_T size = (lstrlenW(name) + 1) * sizeof *name;
	if (!out)
		return E_POINTER;
	if (!(*out = CoTaskMemAlloc(size)))
		return E_OUTOFMEMORY;
	memcpy(*out, name, size);
	return S_OK;
}

static HRESULT WINAPI face_accepts(IPin *self, const AM_MEDIA_TYPE *type)
{
	pin *const mine = of_face(self);
	return !type ? E_POINTER : mine->class->accepts(mine, type) ? S_OK : S_FALSE;
}

static HRESULT WINAPI face_types(IPin *self, IEnumMediaTypes **out)
{
	pin *const mine = of_face(self);
	return out ? make_list(mine->owner, mine, 0, (void **)out) : E_POINTER;
}

/* Every input leads to every output. */
static HRESULT WINAPI face_inner(IPin *self, IPin **out, ULONG *count)
{
	(void)self, (void)out, (void)count;
	return E_NOTIMPL;
}

/* ---- the stream ---- */

static HRESULT WINAPI face_end(IPin *self)
{
	pin *const mine = of_face(self);
	if (mine->direction != PINDIR_INPUT)
		return E_UNEXPECTED;
	if (mine->flushing)
		return S_FALSE;
	InterlockedExchange(&mine->ended, TRUE);
	return mine->class->ended ? mine->class->ended(mine) : S_OK;
}

static HRESULT flush(pin *self, BOOL begins)
{
	if (self->direction != PINDIR_INPUT)
		return E_UNEXPECTED;
	if (begins) {
		InterlockedExchange(&self->flushing, TRUE);
		InterlockedExchange(&self->ended, FALSE);
	}
	if (self->class->flush)
		self->class->flush(self, begins);
	if (!begins)
		InterlockedExchange(&self->flushing, FALSE);
	return S_OK;
}

static HRESULT WINAPI face_begin_flush(IPin *self) { return flush(of_face(self), TRUE); }
static HRESULT WINAPI face_end_flush(IPin *self) { return flush(of_face(self), FALSE); }

static HRESULT WINAPI face_segment(IPin *self, REFERENCE_TIME start, REFERENCE_TIME stop, double rate)
{
	pin *const mine = of_face(self);
	mine->start = start;
	mine->stop = stop;
	mine->rate = rate;
	if (mine->class->segment)
		mine->class->segment(mine);
	return S_OK;
}

static IPinVtbl face_table = {face_query, face_reference, face_release, face_connect, face_receive, face_disconnect, face_connected, face_type, face_info,
	face_direction, face_id, face_accepts, face_types, face_inner, face_end, face_begin_flush, face_end_flush, face_segment};

static HRESULT WINAPI input_allocator(IMemInputPin *self, IMemAllocator **out)
{
	pin *const mine = of_input(self);
	if (!out)
		return E_POINTER;
	if (mine->allocator) {
		*out = mine->allocator;
		IMemAllocator_AddRef(*out);
		return S_OK;
	}
	return make_allocator(out);
}

static HRESULT WINAPI input_notify(IMemInputPin *self, IMemAllocator *allocator, BOOL read_only)
{
	pin *const mine = of_input(self);
	IMemAllocator *const old = mine->allocator;
	if (!allocator)
		return E_POINTER;
	IMemAllocator_AddRef(allocator);
	mine->allocator = allocator;
	mine->read_only = read_only;
	if (old)
		IMemAllocator_Release(old);
	return S_OK;
}

static HRESULT WINAPI input_requirements(IMemInputPin *self, ALLOCATOR_PROPERTIES *out)
{
	(void)self, (void)out;
	return E_NOTIMPL;
}

static HRESULT WINAPI input_sample(IMemInputPin *self, IMediaSample *sample)
{
	pin *const mine = of_input(self);
	AM_MEDIA_TYPE *changed = NULL;
	if (!sample)
		return E_POINTER;
	if (mine->owner->state == State_Stopped)
		return VFW_E_WRONG_STATE;
	if (mine->flushing)
		return S_FALSE;
	if (mine->ended)
		return VFW_E_SAMPLE_REJECTED_EOS;
	if (IMediaSample_GetMediaType(sample, &changed) == S_OK) {
		if (!mine->class->accepts(mine, changed)) {
			delete_type(changed);
			return VFW_E_TYPE_NOT_ACCEPTED;
		}
		clear_type(&mine->type);
		mine->type = *changed;
		CoTaskMemFree(changed);
	}
	return mine->class->receive(mine, sample);
}

static HRESULT WINAPI input_samples(IMemInputPin *self, IMediaSample **samples, LONG count, LONG *done)
{
	HRESULT status = S_OK;
	LONG index;
	if (!samples || !done)
		return E_POINTER;
	for (index = 0; index < count && status == S_OK; ++index)
		status = input_sample(self, samples[index]);
	*done = status == S_OK ? index : index - 1;
	return status;
}

static HRESULT WINAPI input_can_block(IMemInputPin *self)
{
	const pin *const mine = of_input(self);
	for (ULONG index = 0; mine->class->passes && index < mine->owner->count; ++index) {
		const pin *const next = mine->owner->pins[index];
		if (next->direction == PINDIR_OUTPUT && next->receiver && IMemInputPin_ReceiveCanBlock(next->receiver) == S_FALSE)
			return S_FALSE;
	}
	return S_OK;
}

static IMemInputPinVtbl input_table = {input_query, input_reference, input_release, input_allocator, input_notify, input_requirements, input_sample,
	input_samples, input_can_block};

/* Nobody here sends less when a renderer is late: it leaves pictures out. */
static HRESULT WINAPI quality_notify(IQualityControl *self, IBaseFilter *from, Quality message)
{
	(void)self, (void)from, (void)message;
	return S_OK;
}

static HRESULT WINAPI quality_sink(IQualityControl *self, IQualityControl *sink)
{
	(void)self, (void)sink;
	return S_OK;
}

static IQualityControlVtbl quality_table = {quality_query, quality_reference, quality_release, quality_notify, quality_sink};

/* ---- what goes downstream ---- */

HRESULT take_buffer(pin *self, IMediaSample **out)
{
	*out = NULL;
	return self->allocator ? IMemAllocator_GetBuffer(self->allocator, out, NULL, NULL, 0) : VFW_E_NOT_CONNECTED;
}

HRESULT deliver(pin *self, IMediaSample *sample)
{
	return self->receiver ? IMemInputPin_Receive(self->receiver, sample) : VFW_E_NOT_CONNECTED;
}

void deliver_end(pin *self)
{
	if (self->peer)
		IPin_EndOfStream(self->peer);
}

void deliver_flush(pin *self, BOOL begins)
{
	if (!self->peer)
		return;
	if (begins)
		IPin_BeginFlush(self->peer);
	else
		IPin_EndFlush(self->peer);
}

void deliver_segment(pin *self, REFERENCE_TIME start, REFERENCE_TIME stop, double rate)
{
	self->start = start;
	self->stop = stop;
	self->rate = rate;
	if (self->peer)
		IPin_NewSegment(self->peer, start, stop, rate);
}

/* ---- making and freeing ---- */

pin *add_pin(filter *owner, SIZE_T size, PIN_DIRECTION direction, const WCHAR *name, const pin_class *class)
{
	pin *const made = LocalAlloc(LPTR, size);
	pin **grown = made ? LocalAlloc(LPTR, (owner->count + 1) * sizeof *grown) : NULL;
	if (!grown) {
		LocalFree(made);
		return NULL;
	}
	made->face.lpVtbl = &face_table;
	made->input.lpVtbl = &input_table;
	made->quality.lpVtbl = &quality_table;
	made->owner = owner;
	made->class = class;
	made->direction = direction;
	made->rate = 1.0;
	made->stop = MAXLONGLONG;
	lstrcpynW(made->name, name, ARRAYSIZE(made->name));
	EnterCriticalSection(&owner->lock);
	memcpy(grown, owner->pins, owner->count * sizeof *grown);
	grown[owner->count] = made;
	LocalFree(owner->pins);
	owner->pins = grown;
	++owner->count;
	++owner->version;
	LeaveCriticalSection(&owner->lock);
	return made;
}

void remove_pins(filter *owner, ULONG first)
{
	while (owner->count > first) {
		pin *const old = owner->pins[--owner->count];
		if (old->peer) {
			IPin *const peer = old->peer;
			IPin_AddRef(peer);
			leave(old);
			IPin_Disconnect(peer);
			IPin_Release(peer);
		}
		old->retired = owner->retired;
		owner->retired = old;
		++owner->version;
	}
}
