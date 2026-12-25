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

HRESULT make_device(draw *owner, REFIID kind, surface *target, int version, void **out)
{
	*out = NULL;
	if (!(target->about.ddsCaps.dwCaps & DDSCAPS_3DDEVICE))
		return DDERR_INVALIDCAPS;
	if (!drawn_on_card(target) || !open_card(owner))
		return D3DERR_SURFACENOTINVIDMEM;
	device *const made = grab(sizeof *made);
	if (!made)
		return DDERR_OUTOFMEMORY;
	for (int at = 0; at < DEVICE_COUNT; ++at)
		made->faces[at] = (face){device_tables[at], made, 0, at};
	made->held = 1;
	made->version = version;
	made->kind = *kind;
	made->owner = owner;
	made->drawn.dwSize = sizeof made->drawn;
	keep_draw(owner);
	set_target(made, target);
	first_settings(made);
	made->next = devices;
	devices = made;
	*out = &made->faces[version];
	return D3D_OK;
}

/* ---- what it can do ---- */

static HRESULT WINAPI device_caps(IDirect3DDevice7 *self, D3DDEVICEDESC7 *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	describe_device(device_of(self)->owner, &device_of(self)->kind, out);
	return D3D_OK;
}
static HRESULT WINAPI device_old_caps(IDirect3DDevice3 *self, D3DDEVICEDESC *card, D3DDEVICEDESC *other)
{
	device *const from = device_of(self);
	if (!card || !other)
		return DDERR_INVALIDPARAMS;
	const HRESULT status = describe_old_device(from->owner, &from->kind, card);
	return FAILED(status) ? status : describe_old_device(from->owner, &from->kind, other);
}

/* The device without a card reads the formats of numbers and colours alone. */
static const int software_formats = 9;

HRESULT each_texture_format(BOOL hardware, BOOL (*tell)(void *context, DDPIXELFORMAT *format), void *context)
{
	static const struct { DWORD flags, code, bits, red, green, blue, alpha; } formats[] = {{DDPF_RGB, 0, 32, 0xff0000, 0xff00, 0xff, 0}, {DDPF_RGB | DDPF_ALPHAPIXELS, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000},
		{DDPF_RGB, 0, 16, 0xf800, 0x7e0, 0x1f, 0}, {DDPF_RGB, 0, 16, 0x7c00, 0x3e0, 0x1f, 0}, {DDPF_RGB | DDPF_PALETTEINDEXED8, 0, 8, 0, 0, 0, 0}, {DDPF_RGB | DDPF_ALPHAPIXELS, 0, 16, 0x7c00, 0x3e0, 0x1f, 0x8000}, {DDPF_RGB | DDPF_ALPHAPIXELS, 0, 16, 0xf00, 0xf0, 0xf, 0xf000},
		{DDPF_LUMINANCE, 0, 8, 0xff, 0, 0, 0}, {DDPF_LUMINANCE | DDPF_ALPHAPIXELS, 0, 16, 0xff, 0, 0, 0xff00}, {DDPF_BUMPDUDV, 0, 16, 0xff, 0xff00, 0, 0},
		{DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '1'), 0, 0, 0, 0, 0}, {DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '2'), 0, 0, 0, 0, 0}, {DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '3'), 0, 0, 0, 0, 0},
		{DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '4'), 0, 0, 0, 0, 0}, {DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '5'), 0, 0, 0, 0, 0}};
	for (int at = 0; at < (hardware ? (int)ARRAYSIZE(formats) : software_formats); ++at) {
		DDPIXELFORMAT format = {.dwSize = sizeof format, .dwFlags = formats[at].flags, .dwFourCC = formats[at].code};
		format.dwRGBBitCount = formats[at].bits;
		format.dwRBitMask = formats[at].red;
		format.dwGBitMask = formats[at].green;
		format.dwBBitMask = formats[at].blue;
		format.dwRGBAlphaBitMask = formats[at].alpha;
		if (!tell(context, &format))
			break;
	}
	return D3D_OK;
}

typedef struct {
	void *context, *tell;
} format_teller;

static BOOL tell_format(void *context, DDPIXELFORMAT *format)
{
	const format_teller *const teller = context;
	return ((LPD3DENUMPIXELFORMATSCALLBACK)teller->tell)(format, teller->context) != D3DENUMRET_CANCEL;
}
/* The first versions tell a whole description of a surface, and do not know the formats that came later. */
static BOOL tell_surface_format(void *context, DDPIXELFORMAT *format)
{
	const format_teller *const teller = context;
	DDSURFACEDESC about = {.dwSize = sizeof about, .dwFlags = DDSD_CAPS | DDSD_PIXELFORMAT, .ddsCaps = {DDSCAPS_TEXTURE}};
	if (format->dwFlags & (DDPF_FOURCC | DDPF_BUMPDUDV | DDPF_LUMINANCE))
		return TRUE;
	about.ddpfPixelFormat = *format;
	return ((LPD3DENUMTEXTUREFORMATSCALLBACK)teller->tell)(&about, teller->context) != D3DENUMRET_CANCEL;
}
static HRESULT WINAPI device_formats(void *self, void *tell, void *context)
{
	format_teller teller = {context, tell};
	return tell ? each_texture_format(is_hardware(&device_of(self)->kind), version_of(self) >= DEVICE_3 ? tell_format : tell_surface_format, &teller) : DDERR_INVALIDPARAMS;
}
static HRESULT WINAPI device_validate(void *self, DWORD *passes)
{
	if (!passes)
		return DDERR_INVALIDPARAMS;
	*passes = 1;
	return D3D_OK;
}
static HRESULT WINAPI device_info(IDirect3DDevice7 *self, DWORD what, void *out, DWORD size)
{
	if (!out || !size)
		return DDERR_INVALIDPARAMS;
	return S_FALSE;
}
static HRESULT WINAPI device_stats(void *self, D3DSTATS *out)
{
	if (!out || out->dwSize != sizeof *out)
		return DDERR_INVALIDPARAMS;
	*out = device_of(self)->drawn;
	return D3D_OK;
}

/* ---- the scene and its target ---- */

static HRESULT WINAPI device_begin(void *self)
{
	device *const on = device_of(self);
	if (on->in_scene)
		return D3DERR_SCENE_IN_SCENE;
	on->in_scene = TRUE;
	return D3D_OK;
}
static HRESULT WINAPI device_end(void *self)
{
	device *const on = device_of(self);
	if (!on->in_scene)
		return D3DERR_SCENE_NOT_IN_SCENE;
	on->in_scene = FALSE;
	return D3D_OK;
}
static HRESULT WINAPI device_space(void *self, void **out)
{
	device *const from = device_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = hold_draw_face(from->owner, &from->owner->spaces[version_of(self)]);
	return D3D_OK;
}
static const BYTE surface_versions[DEVICE_COUNT] = {FACE_1, FACE_1, FACE_4, FACE_7};

static HRESULT WINAPI device_set_target(void *self, void *target, DWORD flags)
{
	device *const on = device_of(self);
	surface *const wanted = surface_of(target);
	if (!wanted)
		return DDERR_INVALIDPARAMS;
	if (!(wanted->about.ddsCaps.dwCaps & DDSCAPS_3DDEVICE) || !drawn_on_card(wanted))
		return DDERR_INVALIDCAPS;
	ENTER;
	set_target(on, wanted);
	if (on->version == DEVICE_7)
		set_view(on, &(D3DVIEWPORT7){0, 0, wanted->about.dwWidth, wanted->about.dwHeight, 0, 1});
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_target(void *self, void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	ENTER;
	*out = surface_face(device_of(self)->target, surface_versions[version_of(self)]);
	ANSWER(D3D_OK);
}

HRESULT clear_device(device *self, DWORD count, const D3DRECT *parts, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
{
	if (count && !parts)
		return DDERR_INVALIDPARAMS;
	if (flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL) && !self->depth)
		return D3DERR_ZBUFFER_NOTPRESENT;
	if (flags & D3DCLEAR_STENCIL && !(self->depth->about.ddpfPixelFormat.dwFlags & DDPF_STENCILBUFFER))
		return D3DERR_STENCILBUFFER_NOTPRESENT;
	if (!use_device(self, FALSE))
		return DDERR_SURFACELOST;
	card_clear(self->owner->card, count, (const RECT *)parts, flags, color, z, stencil);
	if (flags & D3DCLEAR_TARGET)
		drawn(self->target);
	return D3D_OK;
}
static HRESULT WINAPI device_clear(IDirect3DDevice7 *self, DWORD count, D3DRECT *parts, DWORD flags, D3DCOLOR color, D3DVALUE z, DWORD stencil)
{
	ENTER;
	ANSWER(clear_device(device_of(self), count, parts, flags, color, z, stencil));
}

/* ---- states ---- */

static BOOL is_transform(DWORD state) { return (state >= D3DTRANSFORMSTATE_WORLD && state <= D3DTRANSFORMSTATE_WORLD3) || (state >= D3DTRANSFORMSTATE_TEXTURE0 && state < TRANSFORMS); }
static HRESULT WINAPI device_set_transform(void *self, D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix)
{
	if (!matrix || !is_transform(state))
		return DDERR_INVALIDPARAMS;
	ENTER;
	set_transform(device_of(self), state, matrix);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_transform(void *self, D3DTRANSFORMSTATETYPE state, D3DMATRIX *out)
{
	if (!out || !is_transform(state))
		return DDERR_INVALIDPARAMS;
	*out = device_of(self)->now.transforms[state];
	return D3D_OK;
}
static HRESULT WINAPI device_multiply(void *self, D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix)
{
	D3DMATRIX both;
	if (!matrix || !state || (DWORD)state >= TRANSFORMS)
		return DDERR_INVALIDPARAMS;
	ENTER;
	multiply(&both, matrix, &device_of(self)->now.transforms[state]);
	set_transform(device_of(self), state, &both);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_set_view(IDirect3DDevice7 *self, D3DVIEWPORT7 *about)
{
	device *const on = device_of(self);
	if (!about)
		return DDERR_INVALIDPARAMS;
	if (about->dwX + (ULONGLONG)about->dwWidth > on->target->about.dwWidth || about->dwY + (ULONGLONG)about->dwHeight > on->target->about.dwHeight)
		return DDERR_INVALIDPARAMS;
	ENTER;
	set_view(on, about);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_view(IDirect3DDevice7 *self, D3DVIEWPORT7 *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = device_of(self)->now.view;
	return D3D_OK;
}
static HRESULT WINAPI device_set_material(IDirect3DDevice7 *self, D3DMATERIAL7 *about)
{
	if (!about)
		return DDERR_INVALIDPARAMS;
	ENTER;
	set_material(device_of(self), about);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_material(IDirect3DDevice7 *self, D3DMATERIAL7 *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = device_of(self)->now.material;
	return D3D_OK;
}
static HRESULT WINAPI device_set_light(IDirect3DDevice7 *self, DWORD index, D3DLIGHT7 *about)
{
	if (!about || about->dltType < D3DLIGHT_POINT || about->dltType > D3DLIGHT_DIRECTIONAL)
		return DDERR_INVALIDPARAMS;
	ENTER;
	set_lamp(device_of(self), index, about);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_light(IDirect3DDevice7 *self, DWORD index, D3DLIGHT7 *out)
{
	const settings *const now = &device_of(self)->now;
	if (!out || index >= now->lamp_count || !now->lamps[index].set)
		return DDERR_INVALIDPARAMS;
	*out = now->lamps[index].about;
	return D3D_OK;
}
static HRESULT WINAPI device_light_on(IDirect3DDevice7 *self, DWORD index, WINBOOL on)
{
	ENTER;
	set_lamp_on(device_of(self), index, on != 0);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_is_light_on(IDirect3DDevice7 *self, DWORD index, WINBOOL *out)
{
	const settings *const now = &device_of(self)->now;
	if (!out || index >= now->lamp_count || !now->lamps[index].set)
		return DDERR_INVALIDPARAMS;
	*out = now->lamps[index].on ? 128 : 0;
	return D3D_OK;
}
static HRESULT WINAPI device_set_plane(IDirect3DDevice7 *self, DWORD index, D3DVALUE *plane)
{
	if (!plane)
		return DDERR_INVALIDPARAMS;
	ENTER;
	set_plane(device_of(self), index, plane);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_plane(IDirect3DDevice7 *self, DWORD index, D3DVALUE *out)
{
	if (!out || index >= CLIP_PLANES)
		return DDERR_INVALIDPARAMS;
	memcpy(out, device_of(self)->now.planes[index], sizeof device_of(self)->now.planes[index]);
	return D3D_OK;
}
static HRESULT WINAPI device_set_render(void *self, D3DRENDERSTATETYPE state, DWORD value)
{
	ENTER;
	set_render(device_of(self), state, value);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_render(void *self, D3DRENDERSTATETYPE state, DWORD *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	const int kind = state_kind(device_of(self), state);
	if (kind == STATE_REFUSED)
		return DDERR_INVALIDPARAMS;
	*out = kind == STATE_UNKNOWN ? ~0U : device_of(self)->now.render[state];
	return D3D_OK;
}
static HRESULT WINAPI device_set_stage(void *self, DWORD stage, D3DTEXTURESTAGESTATETYPE state, DWORD value)
{
	ENTER;
	set_stage(device_of(self), stage, state, value);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_stage(void *self, DWORD stage, D3DTEXTURESTAGESTATETYPE state, DWORD *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = stage >= STAGES ? 0 : state && (DWORD)state < (version_of(self) == DEVICE_7 ? STAGE_STATES : D3DTSS_TEXTURETRANSFORMFLAGS) ? device_of(self)->now.stage[stage][state] : ~0U;
	return D3D_OK;
}
/* The third version sets a texture by its interface as a texture, the seventh by its surface. */
static HRESULT WINAPI device_set_texture(void *self, DWORD stage, void *texture)
{
	surface *const wanted = surface_of(texture);
	if (stage >= STAGES)
		return DDERR_INVALIDPARAMS;
	ENTER;
	set_texture(device_of(self), stage, wanted);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_texture(void *self, DWORD stage, void **out)
{
	if (!out || stage >= STAGES)
		return DDERR_INVALIDPARAMS;
	ENTER;
	surface *const found = device_of(self)->now.textures[stage];
	*out = NULL;
	if (found && version_of(self) == DEVICE_7)
		*out = surface_face(found, FACE_7);
	else if (found)
		texture_query(found, &IID_IDirect3DTexture2, out);
	ANSWER(D3D_OK);
}

/* The states of light of the versions before the seventh became states of drawing. */
static HRESULT WINAPI device_set_light_state(void *self, D3DLIGHTSTATETYPE state, DWORD value)
{
	static const BYTE as[] = {0, 0, D3DRENDERSTATE_AMBIENT, 0, D3DRENDERSTATE_FOGVERTEXMODE, D3DRENDERSTATE_FOGTABLESTART, D3DRENDERSTATE_FOGTABLEEND, D3DRENDERSTATE_FOGTABLEDENSITY, D3DRENDERSTATE_COLORVERTEX};
	device *const on = device_of(self);
	if (!state || state >= ARRAYSIZE(as))
		return DDERR_INVALIDPARAMS;
	ENTER;
	on->light_states[state] = value;
	if (state == D3DLIGHTSTATE_MATERIAL)
		use_material(on, value);
	else if (as[state])
		set_render(on, as[state], value);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_get_light_state(void *self, D3DLIGHTSTATETYPE state, DWORD *out)
{
	const device *const from = device_of(self);
	if (!out || !state || state >= ARRAYSIZE(from->light_states))
		return DDERR_INVALIDPARAMS;
	*out = state == D3DLIGHTSTATE_MATERIAL ? from->material : from->light_states[state];
	return D3D_OK;
}

void apply_light_state(device *self, DWORD state, DWORD value) { device_set_light_state(&self->faces[DEVICE_3], state, value); }

/* ---- blocks ---- */

static HRESULT WINAPI device_begin_block(IDirect3DDevice7 *self) { return begin_block(device_of(self)); }
static HRESULT WINAPI device_end_block(IDirect3DDevice7 *self, DWORD *out) { return end_block(device_of(self), out); }
static HRESULT WINAPI device_apply_block(IDirect3DDevice7 *self, DWORD name)
{
	ENTER;
	ANSWER(apply_block(device_of(self), name));
}
static HRESULT WINAPI device_capture_block(IDirect3DDevice7 *self, DWORD name)
{
	ENTER;
	ANSWER(capture_block(device_of(self), name));
}
static HRESULT WINAPI device_delete_block(IDirect3DDevice7 *self, DWORD name)
{
	ENTER;
	ANSWER(delete_block(device_of(self), name));
}
static HRESULT WINAPI device_make_block(IDirect3DDevice7 *self, D3DSTATEBLOCKTYPE kind, DWORD *out)
{
	ENTER;
	ANSWER(make_block(device_of(self), kind, out));
}

/* ---- drawing ---- */

/* Before the third version the vertices are of three kinds. */
static DWORD format_of(void *self, DWORD format) { return version_of(self) > DEVICE_2 ? format : format == D3DVT_VERTEX ? D3DFVF_VERTEX : format == D3DVT_LVERTEX ? D3DFVF_LVERTEX : format == D3DVT_TLVERTEX ? D3DFVF_TLVERTEX : 0; }
static BOOL lights(const device *self, DWORD flags)
{
	/* Before the seventh version there is nothing the lights could fall on without a material. */
	return self->version == DEVICE_7 ? self->now.render[D3DRENDERSTATE_LIGHTING] : self->material && !(flags & D3DDP_DONOTLIGHT);
}

static HRESULT WINAPI device_draw(void *self, D3DPRIMITIVETYPE kind, DWORD format, void *vertices, DWORD count, DWORD flags)
{
	device *const on = device_of(self);
	ENTER;
	ANSWER(draw_vertices(on, kind, format_of(self, format), vertices, count, NULL, 0, lights(on, flags)));
}
static HRESULT WINAPI device_draw_indexed(void *self, D3DPRIMITIVETYPE kind, DWORD format, void *vertices, DWORD count, WORD *indices, DWORD index_count, DWORD flags)
{
	device *const on = device_of(self);
	if (!indices)
		return DDERR_INVALIDPARAMS;
	ENTER;
	ANSWER(draw_vertices(on, kind, format_of(self, format), vertices, count, indices, index_count, lights(on, flags)));
}
static HRESULT WINAPI device_draw_indexed_strided(void *self, D3DPRIMITIVETYPE kind, DWORD format, D3DDRAWPRIMITIVESTRIDEDDATA *from, DWORD count, WORD *indices, DWORD index_count, DWORD flags)
{
	device *const on = device_of(self);
	void *const gathered = from ? gather_vertices(format, from, count) : NULL;
	if (!gathered)
		return from ? DDERR_OUTOFMEMORY : DDERR_INVALIDPARAMS;
	ENTER;
	const HRESULT status = draw_vertices(on, kind, format, gathered, count, indices, index_count, lights(on, flags));
	release(gathered);
	ANSWER(status);
}
static HRESULT WINAPI device_draw_strided(void *self, D3DPRIMITIVETYPE kind, DWORD format, D3DDRAWPRIMITIVESTRIDEDDATA *from, DWORD count, DWORD flags)
{
	return device_draw_indexed_strided(self, kind, format, from, count, NULL, 0, flags);
}

static HRESULT draw_buffer(void *self, DWORD kind, void *vertices, DWORD first, DWORD count, const WORD *indices, DWORD index_count, DWORD flags)
{
	device *const on = device_of(self);
	const vertex_buffer *const from = buffer_of(vertices);
	if (!from)
		return DDERR_INVALIDPARAMS;
	/* Windows says nothing of vertices there are not; they are not drawn. */
	if (first > from->about.dwNumVertices || count > from->about.dwNumVertices - first)
		return D3D_OK;
	ENTER;
	ANSWER(draw_vertices(on, kind, from->about.dwFVF, from->bytes + first * vertex_size(from->about.dwFVF), count, indices, index_count, lights(on, flags)));
}
static HRESULT WINAPI device_draw_buffer(void *self, D3DPRIMITIVETYPE kind, void *vertices, DWORD first, DWORD count, DWORD flags) { return draw_buffer(self, kind, vertices, first, count, NULL, 0, flags); }
static HRESULT WINAPI device_draw_indexed_buffer(void *self, D3DPRIMITIVETYPE kind, void *vertices, DWORD first, DWORD count, WORD *indices, DWORD index_count, DWORD flags)
{
	return indices ? draw_buffer(self, kind, vertices, first, count, indices, index_count, flags) : DDERR_INVALIDPARAMS;
}
static HRESULT WINAPI device_draw_indexed_buffer_3(void *self, D3DPRIMITIVETYPE kind, void *vertices, WORD *indices, DWORD index_count, DWORD flags)
{
	return indices && vertices ? draw_buffer(self, kind, vertices, 0, buffer_of(vertices)->about.dwNumVertices, indices, index_count, flags) : DDERR_INVALIDPARAMS;
}

/* The vertices given one after the other. */
static HRESULT open_loose(void *self, DWORD kind, DWORD format, const void *vertices, DWORD count, BOOL indexed)
{
	device *const on = device_of(self);
	/* A figure that was not ended is forgotten. */
	on->loose.kind = kind;
	on->loose.format = format_of(self, format);
	on->loose.count = on->loose.index_count = 0;
	on->loose.indexed = indexed;
	const DWORD size = vertex_size(on->loose.format);
	if (!size || (indexed && !vertices))
		return DDERR_INVALIDPARAMS;
	release(on->loose.vertices);
	on->loose.room = indexed ? count : 64;
	if (!(on->loose.vertices = grab(on->loose.room * size)))
		return DDERR_OUTOFMEMORY;
	if (indexed) {
		memcpy(on->loose.vertices, vertices, count * size);
		on->loose.count = count;
	}
	on->loose.open = TRUE;
	return D3D_OK;
}
static HRESULT WINAPI device_open(void *self, D3DPRIMITIVETYPE kind, DWORD format, DWORD flags) { return open_loose(self, kind, format, NULL, 0, FALSE); }
static HRESULT WINAPI device_open_indexed(void *self, D3DPRIMITIVETYPE kind, DWORD format, void *vertices, DWORD count, DWORD flags) { return open_loose(self, kind, format, vertices, count, TRUE); }
static HRESULT WINAPI device_vertex(void *self, void *vertex)
{
	device *const on = device_of(self);
	const DWORD size = vertex_size(on->loose.format);
	if (!on->loose.open)
		return D3DERR_NOTINBEGIN;
	if (!vertex)
		return DDERR_INVALIDPARAMS;
	if (on->loose.count == on->loose.room) {
		BYTE *const more = grab(on->loose.room * 2 * size);
		if (!more)
			return DDERR_OUTOFMEMORY;
		memcpy(more, on->loose.vertices, on->loose.count * size);
		release(on->loose.vertices);
		on->loose.vertices = more;
		on->loose.room *= 2;
	}
	memcpy(on->loose.vertices + on->loose.count++ * size, vertex, size);
	return D3D_OK;
}
static HRESULT WINAPI device_index(void *self, WORD index)
{
	device *const on = device_of(self);
	if (!on->loose.open)
		return D3DERR_NOTINBEGIN;
	if (on->loose.index_count == on->loose.index_room) {
		const DWORD room = on->loose.index_room ? on->loose.index_room * 2 : 256;
		WORD *const more = grab(room * sizeof *more);
		if (!more)
			return DDERR_OUTOFMEMORY;
		if (on->loose.index_count)
			memcpy(more, on->loose.indices, on->loose.index_count * sizeof *more);
		release(on->loose.indices);
		on->loose.indices = more;
		on->loose.index_room = room;
	}
	on->loose.indices[on->loose.index_count++] = index;
	return D3D_OK;
}
static HRESULT WINAPI device_close(void *self, DWORD flags)
{
	device *const on = device_of(self);
	if (!on->loose.open)
		return DDERR_INVALIDPARAMS;
	on->loose.open = FALSE;
	ENTER;
	ANSWER(draw_vertices(on, on->loose.kind, on->loose.format, on->loose.vertices, on->loose.count, on->loose.indexed ? on->loose.indices : NULL, on->loose.index_count, lights(on, flags)));
}

static HRESULT WINAPI device_set_clipped(void *self, D3DCLIPSTATUS *from)
{
	if (!from)
		return DDERR_INVALIDPARAMS;
	device_of(self)->clipped = *from;
	return D3D_OK;
}
static HRESULT WINAPI device_get_clipped(void *self, D3DCLIPSTATUS *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = device_of(self)->clipped;
	return D3D_OK;
}

/* Whether balls of the world lie in what is seen, by the six planes of the view. */
static HRESULT WINAPI device_spheres(void *self, D3DVECTOR *centers, D3DVALUE *radii, DWORD count, DWORD flags, DWORD *out)
{
	const settings *const now = &device_of(self)->now;
	/* The answer is in the numbers of the status of clipping: beyond a side for a part, or for the whole. */
	static const DWORD sides[] = {D3DCLIP_LEFT, D3DCLIP_RIGHT, D3DCLIP_TOP, D3DCLIP_BOTTOM, D3DCLIP_FRONT, D3DCLIP_BACK};
	D3DMATRIX all;
	if (!centers || !radii || !out)
		return DDERR_INVALIDPARAMS;
	multiply(&all, &now->transforms[D3DTRANSFORMSTATE_WORLD], &now->transforms[D3DTRANSFORMSTATE_VIEW]);
	multiply(&all, &all, &now->transforms[D3DTRANSFORMSTATE_PROJECTION]);
	const float *const m = (const float *)&all;
	float planes[6][4];
	for (int at = 0; at < 4; ++at) {
		const float x = m[at * 4], y = m[at * 4 + 1], z = m[at * 4 + 2], w = m[at * 4 + 3];
		const float values[] = {w + x, w - x, w - y, w + y, z, w - z};
		for (int plane = 0; plane < 6; ++plane)
			planes[plane][at] = values[plane];
	}
	for (DWORD index = 0; index < count; ++index) {
		const float *const center = (const float *)(centers + index);
		out[index] = 0;
		for (int plane = 0; plane < 6; ++plane) {
			const float *const p = planes[plane];
			const float square = p[0] * p[0] + p[1] * p[1] + p[2] * p[2], distance = p[0] * center[0] + p[1] * center[1] + p[2] * center[2] + p[3], reach = radii[index] * radii[index] * square;
			if (distance * distance < reach)
				out[index] |= sides[plane];
			else if (distance < 0)
				out[index] |= sides[plane] | sides[plane] << 12;
		}
	}
	return D3D_OK;
}

/* ---- textures ---- */

static HRESULT WINAPI device_preload(IDirect3DDevice7 *self, IDirectDrawSurface7 *texture)
{
	surface *const from = surface_of(texture);
	if (!from || !(from->about.ddsCaps.dwCaps & DDSCAPS_TEXTURE))
		return DDERR_INVALIDPARAMS;
	ENTER;
	texture_of(from, FALSE);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_load(IDirect3DDevice7 *self, IDirectDrawSurface7 *to, POINT *place, IDirectDrawSurface7 *from, RECT *part, DWORD flags)
{
	if (!to || !from)
		return DDERR_INVALIDPARAMS;
	ENTER;
	ANSWER(load_part(surface_of(to), place, surface_of(from), part));
}
static HRESULT WINAPI device_swap_textures(void *self, void *first, void *second)
{
	surface *const a = surface_of(first), *const b = surface_of(second);
	if (!a || !b)
		return DDERR_INVALIDPARAMS;
	ENTER;
	swap_textures(a, b);
	/* The numbers in use now mean the other texture. */
	for (device *at = devices; at; at = at->next)
		if (at->version != DEVICE_7 && at->now.render[D3DRENDERSTATE_TEXTUREHANDLE])
			set_render(at, D3DRENDERSTATE_TEXTUREHANDLE, at->now.render[D3DRENDERSTATE_TEXTUREHANDLE]);
	ANSWER(D3D_OK);
}

/* ---- the viewports of the old versions ---- */

static HRESULT WINAPI device_add_view(void *self, void *added)
{
	device *const on = device_of(self);
	view *const with = view_of(added);
	if (!with || with->on)
		return DDERR_INVALIDPARAMS;
	ENTER;
	view **at = &on->views;
	while (*at)
		at = &(*at)->next;
	*at = with;
	with->on = on;
	IUnknown_AddRef((IUnknown *)&with->face);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_delete_view(void *self, void *gone)
{
	view *const with = view_of(gone);
	if (!with || with->on != device_of(self))
		return DDERR_INVALIDPARAMS;
	ENTER;
	leave_view(with);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_next_view(void *self, void *reference, void **out, DWORD flags)
{
	const device *const from = device_of(self);
	view *found = from->views;
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (flags == D3DNEXT_NEXT) {
		if (!reference || view_of(reference)->on != from)
			return DDERR_INVALIDPARAMS;
		found = view_of(reference)->next;
	} else if (flags == D3DNEXT_TAIL) {
		while (found && found->next)
			found = found->next;
	} else if (flags != D3DNEXT_HEAD) {
		return DDERR_INVALIDPARAMS;
	}
	if (!found)
		return D3DERR_NOVIEWPORTS;
	IUnknown_AddRef((IUnknown *)&found->face);
	*out = &found->face;
	return D3D_OK;
}
static HRESULT WINAPI device_use_view(void *self, void *with)
{
	device *const on = device_of(self);
	if (!with || view_of(with)->on != on)
		return DDERR_INVALIDPARAMS;
	ENTER;
	use_view(on, view_of(with));
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_current_view(void *self, void **out)
{
	view *const found = device_of(self)->current;
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (!found)
		return D3DERR_NOCURRENTVIEWPORT;
	IUnknown_AddRef((IUnknown *)&found->face);
	*out = &found->face;
	return D3D_OK;
}

/* ---- the first version, which draws from buffers of commands ---- */

static HRESULT WINAPI device_initialize(void *self, IDirect3D *space, GUID *kind, D3DDEVICEDESC *about) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI device_commands(void *self, D3DEXECUTEBUFFERDESC *about, void **out, IUnknown *outer) { return outer ? CLASS_E_NOAGGREGATION : make_commands(device_of(self), about, out); }
static HRESULT WINAPI device_execute(void *self, void *commands, void *with, DWORD flags)
{
	if (!commands || !with || view_of(with)->on != device_of(self))
		return DDERR_INVALIDPARAMS;
	ENTER;
	ANSWER(run_commands(device_of(self), commands, view_of(with)));
}
/* What lies under a point was never told by any card's driver. */
static HRESULT WINAPI device_pick(void *self, void *commands, void *with, DWORD flags, D3DRECT *part) { return D3D_OK; }
static HRESULT WINAPI device_picked(void *self, DWORD *count, D3DPICKRECORD *out)
{
	if (!count)
		return DDERR_INVALIDPARAMS;
	*count = 0;
	return D3D_OK;
}
static HRESULT WINAPI device_make_matrix(void *self, D3DMATRIXHANDLE *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	D3DMATRIX *const made = grab(sizeof *made);
	if (!made)
		return DDERR_OUTOFMEMORY;
	ENTER;
	*out = name_object(NAMED_MATRIX, made);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_write_matrix(void *self, D3DMATRIXHANDLE name, D3DMATRIX *from)
{
	device *const on = device_of(self);
	ENTER;
	D3DMATRIX *const to = named_object(name, NAMED_MATRIX);
	if (!to || !from)
		ANSWER(DDERR_INVALIDPARAMS);
	*to = *from;
	/* A matrix in use counts at once. */
	for (DWORD state = 1; state < TRANSFORMS; ++state)
		if (on->matrices[state] == name)
			set_transform(on, state, to);
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_read_matrix(void *self, D3DMATRIXHANDLE name, D3DMATRIX *out)
{
	ENTER;
	const D3DMATRIX *const from = named_object(name, NAMED_MATRIX);
	if (!from || !out)
		ANSWER(DDERR_INVALIDPARAMS);
	*out = *from;
	ANSWER(D3D_OK);
}
static HRESULT WINAPI device_delete_matrix(void *self, D3DMATRIXHANDLE name)
{
	ENTER;
	D3DMATRIX *const gone = named_object(name, NAMED_MATRIX);
	if (gone) {
		forget_name(name);
		release(gone);
	}
	ANSWER(D3D_OK);
}

#define ANY (void *)
static const IDirect3DDeviceVtbl first_table = {ANY device_query, ANY device_reference, ANY device_release, ANY device_initialize, ANY device_old_caps, ANY device_swap_textures, ANY device_commands, ANY device_stats, ANY device_execute,
	ANY device_add_view, ANY device_delete_view, ANY device_next_view, ANY device_pick, ANY device_picked, ANY device_formats, ANY device_make_matrix, ANY device_write_matrix, ANY device_read_matrix,
	ANY device_delete_matrix, ANY device_begin, ANY device_end, ANY device_space};
static const IDirect3DDevice2Vtbl second_table = {ANY device_query, ANY device_reference, ANY device_release, ANY device_old_caps, ANY device_swap_textures, ANY device_stats, ANY device_add_view, ANY device_delete_view,
	ANY device_next_view, ANY device_formats, ANY device_begin, ANY device_end, ANY device_space, ANY device_use_view, ANY device_current_view, ANY device_set_target, ANY device_get_target, ANY device_open,
	ANY device_open_indexed, ANY device_vertex, ANY device_index, ANY device_close, ANY device_get_render, ANY device_set_render, ANY device_get_light_state, ANY device_set_light_state, ANY device_set_transform,
	ANY device_get_transform, ANY device_multiply, ANY device_draw, ANY device_draw_indexed, ANY device_set_clipped, ANY device_get_clipped};
static const IDirect3DDevice3Vtbl third_table = {ANY device_query, ANY device_reference, ANY device_release, ANY device_old_caps, ANY device_stats, ANY device_add_view, ANY device_delete_view, ANY device_next_view,
	ANY device_formats, ANY device_begin, ANY device_end, ANY device_space, ANY device_use_view, ANY device_current_view, ANY device_set_target, ANY device_get_target, ANY device_open, ANY device_open_indexed,
	ANY device_vertex, ANY device_index, ANY device_close, ANY device_get_render, ANY device_set_render, ANY device_get_light_state, ANY device_set_light_state, ANY device_set_transform, ANY device_get_transform,
	ANY device_multiply, ANY device_draw, ANY device_draw_indexed, ANY device_set_clipped, ANY device_get_clipped, ANY device_draw_strided, ANY device_draw_indexed_strided, ANY device_draw_buffer,
	ANY device_draw_indexed_buffer_3, ANY device_spheres, ANY device_get_texture, ANY device_set_texture, ANY device_get_stage, ANY device_set_stage, ANY device_validate};
static const IDirect3DDevice7Vtbl last_table = {device_query, device_reference, device_release, device_caps, ANY device_formats, ANY device_begin, ANY device_end, ANY device_space, ANY device_set_target, ANY device_get_target,
	device_clear, ANY device_set_transform, ANY device_get_transform, device_set_view, ANY device_multiply, device_get_view, device_set_material, device_get_material, device_set_light, device_get_light,
	ANY device_set_render, ANY device_get_render, device_begin_block, device_end_block, device_preload, ANY device_draw, ANY device_draw_indexed, ANY device_set_clipped, ANY device_get_clipped, ANY device_draw_strided,
	ANY device_draw_indexed_strided, ANY device_draw_buffer, ANY device_draw_indexed_buffer, ANY device_spheres, ANY device_get_texture, ANY device_set_texture, ANY device_get_stage, ANY device_set_stage,
	ANY device_validate, device_apply_block, device_capture_block, device_delete_block, device_make_block, device_load, device_light_on, device_is_light_on, device_set_plane, device_get_plane, device_info};

const void *const device_tables[DEVICE_COUNT] = {&first_table, &second_table, &third_table, &last_table};
