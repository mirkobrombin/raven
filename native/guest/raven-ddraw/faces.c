/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The interfaces of a surface. The versions before the fourth describe it with the shorter structures. */
#include "direct3d.h"

typedef IDirectDrawSurface7 face7;

static int version_of(void *from) { return ((face *)from)->version; }
static BOOL longer(void *from) { return version_of(from) >= FACE_4; }

static const IID *const versions[FACE_COUNT] = {&IID_IDirectDrawSurface, &IID_IDirectDrawSurface2, &IID_IDirectDrawSurface3, &IID_IDirectDrawSurface4, &IID_IDirectDrawSurface7};

static HRESULT WINAPI surface_query(face7 *self, REFIID iid, void **out)
{
	surface *const from = surface_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (!iid)
		return DDERR_INVALIDPARAMS;
	ENTER;
	if (IsEqualIID(iid, &IID_IUnknown)) {
		*out = surface_face(from, FACE_1);
	} else if (IsEqualIID(iid, &IID_IDirectDrawGammaControl)) {
		if (!from->gamma.held++)
			keep_surface(from);
		*out = &from->gamma;
	}
	for (int version = 0; version < FACE_COUNT && !*out; ++version)
		if (IsEqualIID(iid, versions[version]))
			*out = surface_face(from, version);
	/* The first version of the device is asked of the surface it draws on, by the kind of device. */
	if (!*out && known_device(iid) && !from->owner->modern)
		ANSWER(make_device(from->owner, iid, from, DEVICE_1, out));
	ANSWER(*out ? S_OK : texture_query(from, iid, out));
}
static ULONG WINAPI surface_reference(face7 *self)
{
	ENTER;
	const LONG held = ++((face *)self)->held;
	/* A program may take a reference again on a face it has released, of a surface that came with another. */
	if (held == 1) {
		--((face *)self)->held;
		surface_face(surface_of(self), version_of(self));
	}
	LEAVE;
	return held;
}
static ULONG WINAPI surface_release(face7 *self)
{
	ENTER;
	const LONG left = ((face *)self)->held ? release_face((face *)self) : 0;
	LEAVE;
	return left;
}

/* ---- what hangs on a surface ---- */
