/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The device that draws, in the four versions of its interface. */
#include "direct3d.h"

static device *device_of(void *from) { return from ? ((face *)from)->owner : NULL; }
static int version_of(void *from) { return ((face *)from)->version; }

static const IID *const versions[DEVICE_COUNT] = {&IID_IDirect3DDevice, &IID_IDirect3DDevice2, &IID_IDirect3DDevice3, &IID_IDirect3DDevice7};

/* ---- life ---- */

static device *devices;

void material_changed(DWORD name)
{
	for (device *at = devices; at; at = at->next)
		if (at->material == name)
			use_material(at, name);
}

static HRESULT WINAPI device_query(IDirect3DDevice7 *self, REFIID iid, void **out)
{
	device *const from = device_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = IsEqualIID(iid, &IID_IUnknown) ? self : NULL;
	/* The seventh version stands alone, the ones before are one object. */
	for (int version = 0; version < DEVICE_COUNT && !*out; ++version)
		if (IsEqualIID(iid, versions[version]) && (version == DEVICE_7) == (from->version == DEVICE_7))
			*out = &from->faces[version];
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&from->held);
	return S_OK;
}
static ULONG WINAPI device_reference(IDirect3DDevice7 *self) { return InterlockedIncrement(&device_of(self)->held); }
static ULONG WINAPI device_release(IDirect3DDevice7 *self)
{
	device *const gone = device_of(self);
	const LONG left = InterlockedDecrement(&gone->held);
	if (left)
		return left;
	ENTER;
	draw *const owner = gone->owner;
	device **place = &devices;
	while (*place != gone)
		place = &(*place)->next;
	*place = gone->next;
	if (owner->drawing == gone)
		owner->drawing = NULL;
	while (gone->views)
		leave_view(gone->views);
	drop_blocks(gone);
	drop_settings(&gone->now);
	drop_surface(gone->target);
	if (gone->depth)
		drop_surface(gone->depth);
	release(gone->loose.vertices);
	release(gone->loose.indices);
	release(gone);
	LEAVE;
	unkeep_draw(owner);
	return 0;
}

static surface *depth_of(const surface *target)
{
	for (const attachment *at = target->attached; at; at = at->next)
		if (at->what->about.ddsCaps.dwCaps & DDSCAPS_ZBUFFER)
			return at->what;
	return NULL;
}

static void set_target(device *self, surface *target)
{
	surface *const target_before = self->target, *const depth_before = self->depth;
	keep_surface(target);
	self->target = target;
	if ((self->depth = depth_of(target)))
		keep_surface(self->depth);
	if (target_before)
		drop_surface(target_before);
	if (depth_before)
		drop_surface(depth_before);
	/* What depends on the sizes and the depth is given to the card again. */
	if (self->owner->drawing == self)
		self->owner->drawing = NULL;
}

extern const void *const device_tables[DEVICE_COUNT];
