/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The Direct3D object, which is DirectDraw's own under other interfaces: it tells of the devices there are and makes what they draw with. */
#include "direct3d.h"

static int version_of(void *from) { return ((face *)from)->version; }

static HRESULT WINAPI space_query_face(IDirect3D7 *self, REFIID iid, void **out) { return draw_as(draw_of(self), iid, out); }
static ULONG WINAPI space_reference(IDirect3D7 *self) { return InterlockedIncrement(&((face *)self)->held); }
static ULONG WINAPI space_release(IDirect3D7 *self) { return release_draw_face((face *)self); }

/* An object made for the seventh version has that one alone, and one made before it has all others. */
HRESULT space_query(draw *from, REFIID iid, void **out)
{
	static const IID *const versions[] = {&IID_IDirect3D, &IID_IDirect3D2, &IID_IDirect3D3, &IID_IDirect3D7};
	for (int version = from->modern ? DEVICE_7 : 0; version < (from->modern ? DEVICE_COUNT : DEVICE_7); ++version)
		if (IsEqualIID(iid, versions[version])) {
			*out = hold_draw_face(from, &from->spaces[version]);
			return S_OK;
		}
	return E_NOINTERFACE;
}

/* ---- the devices ---- */

/* Every device is the card. The names stay those programs look for. */
typedef struct {
	const GUID *kind;
	const char *about, *name;
	BOOL hardware, last, before;
} device_name;

static const device_name names[] = {{&IID_IDirect3DRGBDevice, "Microsoft Direct3D RGB Software Emulation", "RGB Emulation", FALSE, TRUE, TRUE},
	{&IID_IDirect3DHALDevice, "Microsoft Direct3D Hardware acceleration through Direct3D HAL", "Direct3D HAL", TRUE, TRUE, TRUE},
	{&IID_IDirect3DTnLHalDevice, "Microsoft Direct3D Hardware Transform and Lighting acceleration capable device", "Direct3D T&L HAL", TRUE, TRUE, FALSE}};

BOOL known_device(REFIID id)
{
	return IsEqualGUID(id, &IID_IDirect3DHALDevice) || IsEqualGUID(id, &IID_IDirect3DTnLHalDevice) || IsEqualGUID(id, &IID_IDirect3DRGBDevice) || IsEqualGUID(id, &IID_IDirect3DMMXDevice) ||
		IsEqualGUID(id, &IID_IDirect3DRampDevice) || IsEqualGUID(id, &IID_IDirect3DRefDevice);
}
BOOL is_hardware(REFIID id) { return IsEqualGUID(id, &IID_IDirect3DHALDevice) || IsEqualGUID(id, &IID_IDirect3DTnLHalDevice); }

void describe_device(draw *owner, REFIID kind, D3DDEVICEDESC7 *out)
{
	card_abilities able = {.texture_side = 4096, .stages = 8, .textures = 8, .lights = 8, .planes = 6};
	if (open_card(owner))
		card_ask(owner->card, &able);
	const BOOL hardware = is_hardware(kind);
	/* The later systems of coordinates of a texture are no wider in the old versions; what came after the seventh is left out. */
	D3DPRIMCAPS primitive = {.dwSize = sizeof primitive, .dwMiscCaps = able.misc & (D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW),
		.dwRasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SUBPIXEL | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_MIPMAPLODBIAS | D3DPRASTERCAPS_ZBIAS |
			D3DPRASTERCAPS_ANISOTROPY | D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_ZFOG | D3DPRASTERCAPS_FOGRANGE,
		.dwZCmpCaps = able.z_compare & 0xff, .dwSrcBlendCaps = able.source_blend & 0x1fff, .dwDestBlendCaps = able.target_blend & 0x1fff, .dwAlphaCmpCaps = able.alpha_compare & 0xff,
		.dwShadeCaps = D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARFLATRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAFLATBLEND |
			D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGFLAT | D3DPSHADECAPS_FOGGOURAUD,
		.dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_TRANSPARENCY | D3DPTEXTURECAPS_BORDER | D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE | D3DPTEXTURECAPS_CUBEMAP |
			D3DPTEXTURECAPS_PROJECTED | D3DPTEXTURECAPS_ALPHAPALETTE,
		.dwTextureFilterCaps = D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MIPNEAREST | D3DPTFILTERCAPS_MIPLINEAR | D3DPTFILTERCAPS_LINEARMIPNEAREST | D3DPTFILTERCAPS_LINEARMIPLINEAR |
			D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MINFANISOTROPIC | D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
			D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC,
		.dwTextureBlendCaps = D3DPTBLENDCAPS_DECAL | D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_DECALALPHA | D3DPTBLENDCAPS_MODULATEALPHA | D3DPTBLENDCAPS_COPY | D3DPTBLENDCAPS_ADD,
		.dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV, .dwStippleWidth = 0, .dwStippleHeight = 0};
	*out = (D3DDEVICEDESC7){.dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX |
			D3DDEVCAPS_CANRENDERAFTERFLIP | D3DDEVCAPS_TEXTURENONLOCALVIDMEM | D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_DRAWPRIMITIVES2EX | (hardware ? 0 : D3DDEVCAPS_TEXTURESYSTEMMEMORY) |
			(hardware ? D3DDEVCAPS_HWRASTERIZATION : 0) | (IsEqualGUID(kind, &IID_IDirect3DTnLHalDevice) ? D3DDEVCAPS_HWTRANSFORMANDLIGHT : 0),
		.dpcLineCaps = primitive, .dpcTriCaps = primitive, .dwDeviceRenderBitDepth = DDBD_16 | DDBD_32, .dwDeviceZBufferBitDepth = DDBD_16 | DDBD_24 | DDBD_32, .dwMinTextureWidth = 1, .dwMinTextureHeight = 1,
		.dwMaxTextureWidth = min(able.texture_side, 4096U), .dwMaxTextureHeight = min(able.texture_side, 4096U), .dwMaxTextureRepeat = 8192, .dwMaxTextureAspectRatio = min(able.texture_side, 4096U),
		.dwMaxAnisotropy = able.anisotropy ? able.anisotropy : 1, .dvGuardBandLeft = -8192, .dvGuardBandTop = -8192, .dvGuardBandRight = 8192, .dvGuardBandBottom = 8192,
		.dwStencilCaps = able.stencil & 0xff, .dwFVFCaps = 8, .dwTextureOpCaps = able.operations & 0xffffff, .wMaxTextureBlendStages = (WORD)min(able.stages, 8U),
		.wMaxSimultaneousTextures = (WORD)min(able.textures, 8U), .dwMaxActiveLights = able.lights ? able.lights : 8, .dvMaxVertexW = 1e10f, .deviceGUID = *kind, .wMaxUserClipPlanes = (WORD)min(able.planes, 6U),
		.wMaxVertexBlendMatrices = (WORD)min(able.matrices, 4U), .dwVertexProcessingCaps = able.processing & 0x7f};
	if (hardware)
		return;
	/* What Windows' own device without a card says, which is what programs that choose it know. */
	out->dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX;
	for (D3DPRIMCAPS *caps = &out->dpcLineCaps; caps <= &out->dpcTriCaps; ++caps) {
		caps->dwMiscCaps = D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW;
		caps->dwRasterCaps = 0x2121f7;
		caps->dwDestBlendCaps = 0x7ff;
		caps->dwTextureCaps = 0xdf;
		caps->dwTextureFilterCaps = 0x303033f;
	}
	out->dwDeviceRenderBitDepth = DDBD_8 | DDBD_16 | DDBD_24 | DDBD_32;
	out->dwDeviceZBufferBitDepth = DDBD_16;
	out->dwMaxTextureWidth = out->dwMaxTextureHeight = 1024;
	out->dwTextureOpCaps = 0x78ff;
	out->dwMaxActiveLights = ~0U;
	out->dwVertexProcessingCaps = 0x3f;
}

HRESULT describe_old_device(draw *owner, REFIID kind, D3DDEVICEDESC *out)
{
	D3DDEVICEDESC7 last;
	const DWORD size = out->dwSize;
	/* The structure grew with the versions: its first 172 bytes are the oldest. */
	if (size != 172 && size != 204 && size != sizeof *out)
		return DDERR_INVALIDPARAMS;
	describe_device(owner, kind, &last);
	const D3DDEVICEDESC all = {.dwSize = size, .dwFlags = D3DDD_COLORMODEL | D3DDD_DEVCAPS | D3DDD_TRANSFORMCAPS | D3DDD_LIGHTINGCAPS | D3DDD_BCLIPPING | D3DDD_LINECAPS | D3DDD_TRICAPS |
			D3DDD_DEVICERENDERBITDEPTH | D3DDD_DEVICEZBUFFERBITDEPTH | D3DDD_MAXBUFFERSIZE | D3DDD_MAXVERTEXCOUNT, .dcmColorModel = D3DCOLOR_RGB, .dwDevCaps = last.dwDevCaps & 0xffff,
		.dtcTransformCaps = {sizeof(D3DTRANSFORMCAPS), D3DTRANSFORMCAPS_CLIP}, .bClipping = TRUE, .dlcLightingCaps = {sizeof(D3DLIGHTINGCAPS), D3DLIGHTCAPS_POINT | D3DLIGHTCAPS_SPOT |
			D3DLIGHTCAPS_DIRECTIONAL | D3DLIGHTCAPS_PARALLELPOINT, D3DLIGHTINGMODEL_RGB, last.dwMaxActiveLights}, .dpcLineCaps = last.dpcLineCaps, .dpcTriCaps = last.dpcTriCaps,
		.dwDeviceRenderBitDepth = last.dwDeviceRenderBitDepth, .dwDeviceZBufferBitDepth = last.dwDeviceZBufferBitDepth, .dwMaxBufferSize = 0, .dwMaxVertexCount = 65536,
		.dwMinTextureWidth = 1, .dwMinTextureHeight = 1, .dwMaxTextureWidth = last.dwMaxTextureWidth, .dwMaxTextureHeight = last.dwMaxTextureHeight, .dwMinStippleWidth = 1, .dwMaxStippleWidth = 32,
		.dwMinStippleHeight = 1, .dwMaxStippleHeight = 32, .dwMaxTextureRepeat = last.dwMaxTextureRepeat, .dwMaxTextureAspectRatio = last.dwMaxTextureAspectRatio, .dwMaxAnisotropy = last.dwMaxAnisotropy,
		.dvGuardBandLeft = last.dvGuardBandLeft, .dvGuardBandTop = last.dvGuardBandTop, .dvGuardBandRight = last.dvGuardBandRight, .dvGuardBandBottom = last.dvGuardBandBottom,
		.dwStencilCaps = last.dwStencilCaps, .dwFVFCaps = last.dwFVFCaps, .dwTextureOpCaps = last.dwTextureOpCaps, .wMaxTextureBlendStages = last.wMaxTextureBlendStages,
		.wMaxSimultaneousTextures = last.wMaxSimultaneousTextures};
	memcpy(out, &all, size);
	return D3D_OK;
}

static HRESULT WINAPI space_devices(IDirect3D7 *self, LPD3DENUMDEVICESCALLBACK7 tell, void *context)
{
	if (!tell)
		return DDERR_INVALIDPARAMS;
	for (int at = 0; at < (int)ARRAYSIZE(names); ++at) {
		D3DDEVICEDESC7 about;
		char description[96], name[32];
		describe_device(draw_of(self), names[at].kind, &about);
		lstrcpynA(description, names[at].about, sizeof description);
		lstrcpynA(name, names[at].name, sizeof name);
		if (tell(description, name, &about, context) == D3DENUMRET_CANCEL)
			break;
	}
	return D3D_OK;
}
static HRESULT WINAPI space_old_devices(IDirect3D7 *self, LPD3DENUMDEVICESCALLBACK tell, void *context)
{
	if (!tell)
		return DDERR_INVALIDPARAMS;
	for (int at = 0; at < (int)ARRAYSIZE(names); ++at) {
		if (!names[at].before)
			continue;
		D3DDEVICEDESC about = {.dwSize = sizeof about}, other = {.dwSize = sizeof other};
		GUID kind = *names[at].kind;
		char description[96], name[32];
		describe_old_device(draw_of(self), names[at].kind, &about);
		/* The other description, of the way the device does not draw, has its size and little else. */
		lstrcpynA(description, names[at].about, sizeof description);
		lstrcpynA(name, names[at].name, sizeof name);
		if (tell(&kind, description, name, names[at].hardware ? &about : &other, names[at].hardware ? &other : &about, context) == D3DENUMRET_CANCEL)
			break;
	}
	return D3D_OK;
}

static HRESULT WINAPI space_find(IDirect3D7 *self, D3DFINDDEVICESEARCH *search, D3DFINDDEVICERESULT *out)
{
	if (!search || !out || search->dwSize != sizeof *search)
		return DDERR_INVALIDPARAMS;
	if (search->dwFlags & D3DFDS_COLORMODEL && search->dcmColorModel != D3DCOLOR_RGB)
		return DDERR_NOTFOUND;
	for (int at = (int)ARRAYSIZE(names) - 1; at >= 0; --at) {
		if (!names[at].before || (search->dwFlags & D3DFDS_GUID && !IsEqualGUID(&search->guid, names[at].kind)) || (search->dwFlags & D3DFDS_HARDWARE && (search->bHardware != 0) != names[at].hardware))
			continue;
		D3DDEVICEDESC about = {.dwSize = sizeof about}, other = {.dwSize = sizeof other};
		describe_old_device(draw_of(self), names[at].kind, &about);
		const D3DFINDDEVICERESULT found = {sizeof found, *names[at].kind, names[at].hardware ? about : other, names[at].hardware ? other : about};
		const DWORD size = min(out->dwSize, sizeof found);
		memcpy(out, &found, size);
		out->dwSize = size;
		return D3D_OK;
	}
	return DDERR_NOTFOUND;
}

/* ---- making ---- */

static HRESULT WINAPI space_initialize(IDirect3D *self, REFIID iid) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI space_light(void *self, IDirect3DLight **out, IUnknown *outer) { return outer ? CLASS_E_NOAGGREGATION : make_light((void **)out); }
static HRESULT WINAPI space_material(void *self, void **out, IUnknown *outer) { return outer ? CLASS_E_NOAGGREGATION : make_material(version_of(self), out); }
static HRESULT WINAPI space_view(void *self, void **out, IUnknown *outer) { return outer ? CLASS_E_NOAGGREGATION : make_view(out); }
static HRESULT WINAPI space_device(void *self, REFCLSID kind, void *target, void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (!target)
		return DDERR_INVALIDOBJECT;
	if (!known_device(kind))
		return DDERR_INVALIDPARAMS;
	ENTER;
	ANSWER(make_device(draw_of(self), kind, surface_of(target), version_of(self), out));
}
static HRESULT WINAPI space_device_3(void *self, REFCLSID kind, void *target, void **out, IUnknown *outer) { return outer ? DDERR_INVALIDPARAMS : space_device(self, kind, target, out); }
static HRESULT WINAPI space_buffer(void *self, D3DVERTEXBUFFERDESC *about, void **out, DWORD flags) { return make_buffer(draw_of(self), about, version_of(self), out); }
static HRESULT WINAPI space_buffer_3(void *self, D3DVERTEXBUFFERDESC *about, void **out, DWORD flags, IUnknown *outer) { return outer ? CLASS_E_NOAGGREGATION : space_buffer(self, about, out, flags); }

static HRESULT WINAPI space_depths(void *self, REFCLSID kind, LPD3DENUMPIXELFORMATSCALLBACK tell, void *context)
{
	/* The device without a card has the stencil below the distance, cards have it above. */
	static const struct { BYTE bits, stencil; BOOL hardware; DWORD flags, mask, stencil_mask; } depths[] = {{16, 0, FALSE, DDPF_ZBUFFER, 0xffff, 0}, {32, 8, FALSE, DDPF_ZBUFFER | DDPF_STENCILBUFFER, 0xffffff00, 0xff},
		{16, 0, TRUE, DDPF_ZBUFFER, 0xffff, 0}, {24, 0, TRUE, DDPF_ZBUFFER, 0xffffff, 0}, {32, 0, TRUE, DDPF_ZBUFFER, 0xffffff, 0}, {32, 8, TRUE, DDPF_ZBUFFER | DDPF_STENCILBUFFER, 0xffffff, 0xff000000}};
	if (!tell || !kind)
		return DDERR_INVALIDPARAMS;
	if (!known_device(kind))
		return DDERR_NOZBUFFERHW;
	for (int at = 0; at < (int)ARRAYSIZE(depths); ++at) {
		if (depths[at].hardware != is_hardware(kind))
			continue;
		DDPIXELFORMAT format = {.dwSize = sizeof format, .dwFlags = depths[at].flags};
		format.dwZBufferBitDepth = depths[at].bits;
		format.dwStencilBitDepth = depths[at].stencil;
		format.dwZBitMask = depths[at].mask;
		format.dwStencilBitMask = depths[at].stencil_mask;
		if (tell(&format, context) == D3DENUMRET_CANCEL)
			break;
	}
	return D3D_OK;
}
static HRESULT WINAPI space_evict(void *self) { return D3D_OK; }

#define ANY (void *)
static const IDirect3DVtbl first_table = {ANY space_query_face, ANY space_reference, ANY space_release, space_initialize, ANY space_old_devices, ANY space_light, ANY space_material, ANY space_view, ANY space_find};
static const IDirect3D2Vtbl second_table = {ANY space_query_face, ANY space_reference, ANY space_release, ANY space_old_devices, ANY space_light, ANY space_material, ANY space_view, ANY space_find, ANY space_device};
static const IDirect3D3Vtbl third_table = {ANY space_query_face, ANY space_reference, ANY space_release, ANY space_old_devices, ANY space_light, ANY space_material, ANY space_view, ANY space_find, ANY space_device_3,
	ANY space_buffer_3, ANY space_depths, ANY space_evict};
static const IDirect3D7Vtbl last_table = {space_query_face, space_reference, space_release, space_devices, ANY space_device, ANY space_buffer, ANY space_depths, ANY space_evict};

const void *const space_tables[DEVICE_COUNT] = {&first_table, &second_table, &third_table, &last_table};
