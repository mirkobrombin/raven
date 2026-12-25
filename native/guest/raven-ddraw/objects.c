/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Materials, lights and viewports, which are objects of their own before the seventh version. */
#include "direct3d.h"

/* ---- materials ---- */

static material *material_of(void *from) { return ((face *)from)->owner; }

static HRESULT WINAPI material_query(void *self, REFIID iid, void **out)
{
	static const IID *const versions[] = {&IID_IDirect3DMaterial, &IID_IDirect3DMaterial2, &IID_IDirect3DMaterial3};
	material *const from = material_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = IsEqualIID(iid, &IID_IUnknown) ? self : NULL;
	for (int version = 0; version < (int)ARRAYSIZE(versions) && !*out; ++version)
		if (IsEqualIID(iid, versions[version]))
			*out = &from->faces[version];
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&from->held);
	return S_OK;
}
static ULONG WINAPI material_reference(void *self) { return InterlockedIncrement(&material_of(self)->held); }
static ULONG WINAPI material_release(void *self)
{
	material *const gone = material_of(self);
	const LONG left = InterlockedDecrement(&gone->held);
	if (!left) {
		ENTER;
		forget_name(gone->name);
		LEAVE;
		release(gone);
	}
	return left;
}
static HRESULT WINAPI material_initialize(void *self, IDirect3D *space) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI material_set(void *self, D3DMATERIAL *about)
{
	material *const to = material_of(self);
	if (!about || about->dwSize != sizeof *about)
		return DDERR_INVALIDPARAMS;
	ENTER;
	to->about = *about;
	if (to->name)
		material_changed(to->name);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI material_get(void *self, D3DMATERIAL *out)
{
	if (!out || out->dwSize != sizeof *out)
		return DDERR_INVALIDPARAMS;
	*out = material_of(self)->about;
	out->dwSize = sizeof *out;
	return D3D_OK;
}
static HRESULT WINAPI material_name(void *self, void *on, D3DMATERIALHANDLE *out)
{
	material *const from = material_of(self);
	if (!on || !out)
		return DDERR_INVALIDPARAMS;
	ENTER;
	*out = from->name = name_object(NAMED_MATERIAL, from);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI material_reserve(void *self) { return DDERR_UNSUPPORTED; }

#define ANY (void *)
static const IDirect3DMaterialVtbl first_material = {ANY material_query, ANY material_reference, ANY material_release, ANY material_initialize, ANY material_set, ANY material_get, ANY material_name, ANY material_reserve,
	ANY material_reserve};
static const IDirect3DMaterial2Vtbl later_material = {ANY material_query, ANY material_reference, ANY material_release, ANY material_set, ANY material_get, ANY material_name};

HRESULT make_material(int version, void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	material *const made = grab(sizeof *made);
	*out = made ? &made->faces[min(version, 2)] : NULL;
	if (!made)
		return DDERR_OUTOFMEMORY;
	for (int at = 0; at < 3; ++at)
		made->faces[at] = (face){at ? (const void *)&later_material : &first_material, made, 0, at};
	made->held = 1;
	made->about.dwSize = sizeof made->about;
	return D3D_OK;
}

/* The five fields of the seventh version lie in the old structure after its size. */
void use_material(device *self, DWORD name)
{
	const material *const from = named_object(name, NAMED_MATERIAL);
	self->material = name;
	if (from)
		set_material(self, (const D3DMATERIAL7 *)&from->about.diffuse);
}
