/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: objects that can be a part of another one. */
#include "quartz.h"

static joint *of_own(IUnknown *self) { return CONTAINING_RECORD(self, joint, own); }

static HRESULT WINAPI own_query(IUnknown *self, REFIID iid, void **out)
{
	joint *const mine = of_own(self);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same(iid, &IID_IUnknown))
		return mine->find(mine->owner, iid, out);
	*out = self;
	IUnknown_AddRef(self);
	return S_OK;
}

static ULONG WINAPI own_reference(IUnknown *self) { return InterlockedIncrement(&of_own(self)->references); }

static ULONG WINAPI own_release(IUnknown *self)
{
	joint *const mine = of_own(self);
	const ULONG left = InterlockedDecrement(&mine->references);
	if (left)
		return left;
	/* The parts of the object may still take and drop references while it goes. */
	mine->references = 1 << 30;
	mine->destroy(mine->owner);
	return 0;
}

static IUnknownVtbl own_table = {own_query, own_reference, own_release};

void open_joint(joint *self, void *owner, IUnknown *outer, joint_find *find, joint_destroy *destroy)
{
	self->own.lpVtbl = &own_table;
	self->whole = outer ? outer : &self->own;
	self->references = 1;
	self->find = find;
	self->destroy = destroy;
	self->owner = owner;
}

HRESULT query_joint(joint *self, REFIID iid, void **out) { return IUnknown_QueryInterface(self->whole, iid, out); }
ULONG reference_joint(joint *self) { return IUnknown_AddRef(self->whole); }
ULONG release_joint(joint *self) { return IUnknown_Release(self->whole); }

HRESULT hand_out(joint *self, REFIID iid, void **out)
{
	const HRESULT status = own_query(&self->own, iid, out);
	own_release(&self->own);
	return status;
}
