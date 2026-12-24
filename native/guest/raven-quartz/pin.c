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
