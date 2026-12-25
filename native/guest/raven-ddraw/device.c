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
