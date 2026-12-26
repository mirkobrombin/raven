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

/* ---- lights ---- */

static light *light_of(void *from) { return from ? ((face *)from)->owner : NULL; }

static HRESULT WINAPI light_query(void *self, REFIID iid, void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDirect3DLight) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&((face *)self)->held);
	return S_OK;
}
static ULONG WINAPI light_reference(void *self) { return InterlockedIncrement(&((face *)self)->held); }
static ULONG WINAPI light_release(void *self)
{
	const LONG left = InterlockedDecrement(&((face *)self)->held);
	if (!left)
		release(light_of(self));
	return left;
}

/* The lights of a viewport, numbered in their order, when it is the one that is drawn in. */
static void send_lights(view *from)
{
	device *const on = from->on;
	DWORD index = 0;
	if (!on || on->current != from)
		return;
	for (const light *at = from->lights; at; at = at->next, ++index) {
		const D3DLIGHT2 *const about = &at->about;
		const BOOL shines = about->dwSize == sizeof(D3DLIGHT) || about->dwFlags & D3DLIGHT_ACTIVE;
		D3DLIGHT7 sent = {.dltType = about->dltType, .dcvDiffuse = about->dcvColor, .dvPosition = about->dvPosition, .dvDirection = about->dvDirection, .dvRange = about->dvRange, .dvFalloff = about->dvFalloff,
			.dvAttenuation0 = about->dvAttenuation0, .dvAttenuation1 = about->dvAttenuation1, .dvAttenuation2 = about->dvAttenuation2, .dvTheta = about->dvTheta, .dvPhi = about->dvPhi};
		if (about->dwSize == sizeof(D3DLIGHT) || !(about->dwFlags & D3DLIGHT_NO_SPECULAR))
			sent.dcvSpecular = about->dcvColor;
		if (about->dltType) {
			set_lamp(on, index, &sent);
			set_lamp_on(on, index, shines);
		} else if (index < on->now.lamp_count && on->now.lamps[index].set) {
			set_lamp_on(on, index, FALSE);
		}
	}
	for (; index < on->now.lamp_count; ++index)
		if (on->now.lamps[index].set && on->now.lamps[index].on)
			set_lamp_on(on, index, FALSE);
}

static HRESULT WINAPI light_initialize(void *self, IDirect3D *space) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI light_set(void *self, D3DLIGHT *about)
{
	light *const to = light_of(self);
	if (!about || (about->dwSize != sizeof(D3DLIGHT) && about->dwSize != sizeof(D3DLIGHT2)))
		return DDERR_INVALIDPARAMS;
	ENTER;
	memset(&to->about, 0, sizeof to->about);
	memcpy(&to->about, about, about->dwSize);
	if (to->on)
		send_lights(to->on);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI light_get(void *self, D3DLIGHT *out)
{
	if (!out || (out->dwSize != sizeof(D3DLIGHT) && out->dwSize != sizeof(D3DLIGHT2)))
		return DDERR_INVALIDPARAMS;
	const DWORD size = out->dwSize;
	memcpy(out, &light_of(self)->about, size);
	out->dwSize = size;
	return D3D_OK;
}

static const IDirect3DLightVtbl light_table = {ANY light_query, ANY light_reference, ANY light_release, ANY light_initialize, ANY light_set, ANY light_get};

HRESULT make_light(void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	light *const made = grab(sizeof *made);
	*out = made ? &made->face : NULL;
	if (!made)
		return DDERR_OUTOFMEMORY;
	made->face = (face){&light_table, made, 1, 0};
	return D3D_OK;
}

/* ---- viewports ---- */

view *view_of(void *from) { return from ? ((face *)from)->owner : NULL; }

static HRESULT WINAPI view_query(void *self, REFIID iid, void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	/* The versions only add functions at the end, so one table serves them all. */
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDirect3DViewport) || IsEqualIID(iid, &IID_IDirect3DViewport2) || IsEqualIID(iid, &IID_IDirect3DViewport3) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&((face *)self)->held);
	return S_OK;
}
static ULONG WINAPI view_reference(void *self) { return InterlockedIncrement(&((face *)self)->held); }
static void drop_light(view *from, light **at)
{
	light *const gone = *at;
	*at = gone->next;
	gone->next = NULL;
	gone->on = NULL;
	light_release(&gone->face);
}
static ULONG WINAPI view_release(void *self)
{
	view *const gone = view_of(self);
	const LONG left = InterlockedDecrement(&gone->face.held);
	if (left)
		return left;
	ENTER;
	while (gone->lights)
		drop_light(gone, &gone->lights);
	if (gone->depth)
		drop_surface(gone->depth);
	LEAVE;
	release(gone);
	return 0;
}
static HRESULT WINAPI view_initialize(void *self, IDirect3D *space) { return DDERR_ALREADYINITIALIZED; }

/* The program sees what it asks for in the volume of the structure it gave, whose depths become the whole range of the depth buffer. */
void view_volume(const view *from, D3DMATRIX *out)
{
	const D3DVIEWPORT2 *const about = &from->about;
	const float near_z = from->old ? 0 : about->dvMinZ, deep = from->old ? 1 : about->dvMaxZ - about->dvMinZ;
	const float wide = about->dvClipWidth ? about->dvClipWidth : 2, high = about->dvClipHeight ? about->dvClipHeight : 2, thick = deep ? deep : 1;
	const float values[16] = {2 / wide, 0, 0, 0, 0, 2 / high, 0, 0, 0, 0, 1 / thick, 0, -(about->dvClipX * 2 / wide + 1), 1 - about->dvClipY * 2 / high, -near_z / thick, 1};
	memcpy(out, values, sizeof values);
}

void use_view(device *self, view *with)
{
	self->current = with;
	if (!with)
		return;
	set_view(self, &(D3DVIEWPORT7){with->about.dwX, with->about.dwY, with->about.dwWidth, with->about.dwHeight, 0, 1});
	send_lights(with);
}
void leave_view(view *from)
{
	device *const on = from->on;
	view **at = &on->views;
	while (*at && *at != from)
		at = &(*at)->next;
	if (*at)
		*at = from->next;
	if (on->current == from)
		on->current = NULL;
	from->next = NULL;
	from->on = NULL;
	view_release(&from->face);
}

static HRESULT place_view(view *to)
{
	const device *const on = to->on;
	if (on && (to->about.dwX + (ULONGLONG)to->about.dwWidth > on->target->about.dwWidth || to->about.dwY + (ULONGLONG)to->about.dwHeight > on->target->about.dwHeight))
		return DDERR_INVALIDPARAMS;
	return D3D_OK;
}
static HRESULT WINAPI view_set(void *self, D3DVIEWPORT *about)
{
	view *const to = view_of(self);
	if (!about || about->dwSize != sizeof *about)
		return DDERR_INVALIDPARAMS;
	if (!to->on)
		return D3DERR_VIEWPORTHASNODEVICE;
	ENTER;
	const D3DVIEWPORT2 before = to->about;
	const float wide = about->dvScaleX ? about->dwWidth / about->dvScaleX : 2, high = about->dvScaleY ? about->dwHeight / about->dvScaleY : 2;
	/* The scale says how many pixels one unit has, around the middle. */
	to->about = (D3DVIEWPORT2){sizeof to->about, about->dwX, about->dwY, about->dwWidth, about->dwHeight, -wide / 2, high / 2, wide, high, about->dvMinZ, about->dvMaxZ};
	if (FAILED(place_view(to))) {
		to->about = before;
		ANSWER(DDERR_INVALIDPARAMS);
	}
	to->first = *about;
	to->old = to->set = TRUE;
	if (to->on->current == to)
		use_view(to->on, to);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI view_get(void *self, D3DVIEWPORT *out)
{
	const view *const from = view_of(self);
	if (!out || out->dwSize != sizeof *out)
		return DDERR_INVALIDPARAMS;
	if (!from->on)
		return D3DERR_VIEWPORTHASNODEVICE;
	if (!from->set)
		return D3DERR_VIEWPORTDATANOTSET;
	const D3DVIEWPORT2 *const about = &from->about;
	*out = from->old ? from->first : (D3DVIEWPORT){sizeof *out, about->dwX, about->dwY, about->dwWidth, about->dwHeight, about->dvClipWidth ? about->dwWidth / about->dvClipWidth : 0,
		about->dvClipHeight ? about->dwHeight / about->dvClipHeight : 0, about->dvClipX + about->dvClipWidth, about->dvClipY, about->dvMinZ, about->dvMaxZ};
	return D3D_OK;
}
static HRESULT WINAPI view_set_2(void *self, D3DVIEWPORT2 *about)
{
	view *const to = view_of(self);
	if (!about || about->dwSize != sizeof *about)
		return DDERR_INVALIDPARAMS;
	if (!to->on)
		return D3DERR_VIEWPORTHASNODEVICE;
	ENTER;
	const D3DVIEWPORT2 before = to->about;
	to->about = *about;
	if (FAILED(place_view(to))) {
		to->about = before;
		ANSWER(DDERR_INVALIDPARAMS);
	}
	to->old = FALSE;
	to->set = TRUE;
	if (to->on->current == to)
		use_view(to->on, to);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI view_get_2(void *self, D3DVIEWPORT2 *out)
{
	const view *const from = view_of(self);
	if (!out || out->dwSize != sizeof *out)
		return DDERR_INVALIDPARAMS;
	if (!from->on)
		return D3DERR_VIEWPORTHASNODEVICE;
	if (!from->set)
		return D3DERR_VIEWPORTDATANOTSET;
	*out = from->about;
	return D3D_OK;
}

/* The device as it is while something is done in this viewport, which may not be the current one. */
static view *borrow_device(view *with)
{
	view *const before = with->on->current;
	if (before != with)
		use_view(with->on, with);
	return before;
}
static void give_back(view *with, view *before)
{
	if (before != with)
		use_view(with->on, before);
}

static HRESULT WINAPI view_transform(void *self, DWORD count, D3DTRANSFORMDATA *data, DWORD flags, DWORD *outside)
{
	view *const with = view_of(self);
	if (!data || data->dwSize != sizeof *data || !data->lpIn || !data->lpOut || !(flags & (D3DTRANSFORM_CLIPPED | D3DTRANSFORM_UNCLIPPED)))
		return DDERR_INVALIDPARAMS;
	if (!with->on)
		return D3DERR_VIEWPORTHASNODEVICE;
	ENTER;
	DWORD all = ~0U, any = 0;
	view *const before = borrow_device(with);
	for (DWORD index = 0; index < count; ++index) {
		const float *const from = (const float *)((const BYTE *)data->lpIn + index * data->dwInSize);
		float *const to = (float *)((BYTE *)data->lpOut + index * data->dwOutSize);
		lit_vertex worked;
		work_vertices(with->on, WORK_TRANSFORM, D3DFVF_XYZ, (const BYTE *)from, 1, &worked);
		const DWORD clip = flags & D3DTRANSFORM_CLIPPED ? clip_flags(&worked) : 0;
		all &= clip;
		any |= clip;
		if (flags & D3DTRANSFORM_CLIPPED && data->lpHOut) {
			D3DHVERTEX *const place = data->lpHOut + index;
			place->dwFlags = clip;
			place->hx = worked.x;
			place->hy = worked.y;
			place->hz = worked.z;
		}
		/* One outside keeps what the program's memory had but for its depth. */
		if (!clip)
			place_vertex(with->on, &worked, to);
		else if (worked.w != 0)
			to[3] = 1 / worked.w;
	}
	give_back(with, before);
	if (flags & D3DTRANSFORM_CLIPPED) {
		data->dwClipIntersection = count ? all : 0;
		data->dwClipUnion = any;
	}
	if (outside)
		*outside = count ? all : 0;
	ANSWER(D3D_OK);
}
static HRESULT WINAPI view_light(void *self, DWORD count, D3DLIGHTDATA *data) { return DDERR_UNSUPPORTED; }

static HRESULT WINAPI view_set_background(void *self, D3DMATERIALHANDLE name)
{
	ENTER;
	if (name && !named_object(name, NAMED_MATERIAL))
		ANSWER(DDERR_INVALIDPARAMS);
	view_of(self)->background = name;
	ANSWER(D3D_OK);
}
static HRESULT WINAPI view_background(void *self, D3DMATERIALHANDLE *out, WINBOOL *valid)
{
	const DWORD name = view_of(self)->background;
	if (valid)
		*valid = name != 0;
	if (out)
		*out = name;
	return D3D_OK;
}
static HRESULT WINAPI view_set_depth(void *self, void *from)
{
	view *const to = view_of(self);
	surface *const wanted = surface_of(from), *const before = to->depth;
	ENTER;
	if (wanted)
		keep_surface(wanted);
	to->depth = wanted;
	if (before)
		drop_surface(before);
	ANSWER(D3D_OK);
}
static HRESULT depth_face(view *from, int version, void **out, WINBOOL *valid)
{
	ENTER;
	if (valid)
		*valid = from->depth != NULL;
	if (out)
		*out = from->depth ? surface_face(from->depth, version) : NULL;
	ANSWER(D3D_OK);
}
static HRESULT WINAPI view_depth(void *self, void **out, WINBOOL *valid) { return depth_face(view_of(self), FACE_1, out, valid); }
static HRESULT WINAPI view_depth_4(void *self, void **out, WINBOOL *valid) { return depth_face(view_of(self), FACE_4, out, valid); }

static HRESULT clear_view(view *with, DWORD count, const D3DRECT *parts, DWORD flags, DWORD color, float z, DWORD stencil)
{
	if (!with->on)
		return D3DERR_VIEWPORTHASNODEVICE;
	if (!count || !parts)
		return D3D_OK;
	ENTER;
	view *const before = borrow_device(with);
	const HRESULT status = clear_device(with->on, count, parts, flags, color, z, stencil);
	give_back(with, before);
	ANSWER(status);
}
static DWORD color_byte(float value) { return value <= 0 ? 0 : value >= 1 ? 255 : (DWORD)(value * 255); }
static HRESULT WINAPI view_clear(void *self, DWORD count, D3DRECT *parts, DWORD flags)
{
	view *const with = view_of(self);
	const material *const from = named_object(with->background, NAMED_MATERIAL);
	/* The background's own colour, whatever light there is. */
	const DWORD color = from ? color_byte(from->about.diffuse.r) << 16 | color_byte(from->about.diffuse.g) << 8 | color_byte(from->about.diffuse.b) | 0xff000000 : 0;
	if (with->on && !with->on->depth)
		flags &= ~(DWORD)D3DCLEAR_ZBUFFER;
	return clear_view(with, count, parts, flags & (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER), color, 1, 0);
}
static HRESULT WINAPI view_clear_2(void *self, DWORD count, D3DRECT *parts, DWORD flags, DWORD color, D3DVALUE z, DWORD stencil) { return clear_view(view_of(self), count, parts, flags, color, z, stencil); }

static HRESULT WINAPI view_add_light(void *self, void *added)
{
	view *const to = view_of(self);
	light *const with = light_of(added);
	if (!with)
		return DDERR_INVALIDPARAMS;
	if (with->on)
		return D3DERR_LIGHTHASVIEWPORT;
	ENTER;
	light **at = &to->lights;
	while (*at)
		at = &(*at)->next;
	*at = with;
	with->on = to;
	light_reference(&with->face);
	send_lights(to);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI view_delete_light(void *self, void *gone)
{
	view *const from = view_of(self);
	light *const with = light_of(gone);
	if (!with || with->on != from)
		return D3DERR_LIGHTNOTINTHISVIEWPORT;
	ENTER;
	light **at = &from->lights;
	while (*at != with)
		at = &(*at)->next;
	drop_light(from, at);
	send_lights(from);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI view_next_light(void *self, void *reference, void **out, DWORD flags)
{
	const view *const from = view_of(self);
	light *found = from->lights;
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (flags == D3DNEXT_NEXT) {
		if (!reference || light_of(reference)->on != from)
			return DDERR_INVALIDPARAMS;
		found = light_of(reference)->next;
	} else if (flags == D3DNEXT_TAIL) {
		while (found && found->next)
			found = found->next;
	} else if (flags != D3DNEXT_HEAD) {
		return DDERR_INVALIDPARAMS;
	}
	if (found) {
		light_reference(&found->face);
		*out = &found->face;
	}
	return D3D_OK;
}

static const IDirect3DViewport3Vtbl view_table = {ANY view_query, ANY view_reference, ANY view_release, ANY view_initialize, ANY view_get, ANY view_set, ANY view_transform, ANY view_light, ANY view_set_background,
	ANY view_background, ANY view_set_depth, ANY view_depth, ANY view_clear, ANY view_add_light, ANY view_delete_light, ANY view_next_light, ANY view_get_2, ANY view_set_2, ANY view_set_depth, ANY view_depth_4,
	ANY view_clear_2};

HRESULT make_view(void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	view *const made = grab(sizeof *made);
	*out = made ? &made->face : NULL;
	if (!made)
		return DDERR_OUTOFMEMORY;
	made->face = (face){&view_table, made, 1, 0};
	made->about.dwSize = sizeof made->about;
	return D3D_OK;
}
