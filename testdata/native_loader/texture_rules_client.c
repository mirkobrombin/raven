/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What D3DX makes of the sizes, formats and uses asked of a texture, told by a graphics card that this program plays itself; then how textures
 * are filled, made smaller and read from files. */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#define D3DX_DEFAULT ((UINT)-1)
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "texture_rules_answers.inc"
#endif

typedef HRESULT (WINAPI *check_flat)(IDirect3DDevice9 *, UINT *, UINT *, UINT *, DWORD, D3DFORMAT *, D3DPOOL);
typedef HRESULT (WINAPI *check_cube)(IDirect3DDevice9 *, UINT *, UINT *, DWORD, D3DFORMAT *, D3DPOOL);
typedef HRESULT (WINAPI *check_deep)(IDirect3DDevice9 *, UINT *, UINT *, UINT *, UINT *, DWORD, D3DFORMAT *, D3DPOOL);
static check_flat flat;
static check_cube cube;
static check_deep deep;

/* ---- the card ---- */

static const D3DFORMAT formats[] = {D3DFMT_R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_X8R8G8B8, D3DFMT_R5G6B5, D3DFMT_X1R5G5B5, D3DFMT_A1R5G5B5, D3DFMT_A4R4G4B4,
	D3DFMT_R3G3B2, D3DFMT_A8, D3DFMT_A8R3G3B2, D3DFMT_X4R4G4B4, D3DFMT_A2B10G10R10, D3DFMT_A8B8G8R8, D3DFMT_X8B8G8R8, D3DFMT_G16R16, D3DFMT_A2R10G10B10,
	D3DFMT_A16B16G16R16, D3DFMT_A8P8, D3DFMT_P8, D3DFMT_L8, D3DFMT_A8L8, D3DFMT_A4L4, D3DFMT_V8U8, D3DFMT_L6V5U5, D3DFMT_X8L8V8U8, D3DFMT_Q8W8V8U8,
	D3DFMT_V16U16, D3DFMT_A2W10V10U10, D3DFMT_UYVY, D3DFMT_R8G8_B8G8, D3DFMT_YUY2, D3DFMT_G8R8_G8B8, D3DFMT_DXT1, D3DFMT_DXT2, D3DFMT_DXT3, D3DFMT_DXT4,
	D3DFMT_DXT5, D3DFMT_D16_LOCKABLE, D3DFMT_D32, D3DFMT_D15S1, D3DFMT_D24S8, D3DFMT_D24X8, D3DFMT_D24X4S4, D3DFMT_D16, D3DFMT_D32F_LOCKABLE,
	D3DFMT_D24FS8, D3DFMT_L16, D3DFMT_Q16W16V16U16, D3DFMT_R16F, D3DFMT_G16R16F, D3DFMT_A16B16G16R16F, D3DFMT_R32F, D3DFMT_G32R32F, D3DFMT_A32B32G32R32F,
	D3DFMT_CxV8U8};
static BOOL refused[ARRAYSIZE(formats)];
static D3DCAPS9 caps;
static D3DFORMAT screen = D3DFMT_X8R8G8B8;
static DWORD asked_uses, refused_uses;
static UINT asked_adapter, asked_type, asked_mode;
static D3DRESOURCETYPE asked_kind;

static void WINAPI not_expected(void)
{
	note("a call nobody expected\n");
	ExitProcess(3);
}

/* Whether the card says it is one of the extended kind. */
static BOOL extended;

static HRESULT WINAPI own_query(IUnknown *self, REFIID iid, void **out)
{
	(void)iid;
	*out = extended ? self : NULL;
	return extended ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI own_count(IUnknown *self) { return (void)self, 2; }

static HRESULT WINAPI own_format(IDirect3D9 *self, UINT adapter, D3DDEVTYPE type, D3DFORMAT mode, DWORD use, D3DRESOURCETYPE kind, D3DFORMAT format)
{
	(void)self;
	asked_adapter = adapter;
	asked_type = type;
	asked_mode = mode;
	asked_uses |= use;
	asked_kind = kind;
	if (use & refused_uses)
		return D3DERR_NOTAVAILABLE;
	for (int at = 0; at < ARRAYSIZE(formats); ++at)
		if (formats[at] == format)
			return refused[at] ? D3DERR_NOTAVAILABLE : D3D_OK;
	return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI own_caps(IDirect3DDevice9 *self, D3DCAPS9 *out) { return (void)self, *out = caps, D3D_OK; }
static HRESULT WINAPI own_mode(IDirect3DDevice9 *self, UINT chain, D3DDISPLAYMODE *out)
{
	(void)self;
	(void)chain;
	*out = (D3DDISPLAYMODE){640, 480, 60, screen};
	return D3D_OK;
}
static HRESULT WINAPI own_parameters(IDirect3DDevice9 *self, D3DDEVICE_CREATION_PARAMETERS *out)
{
	(void)self;
	*out = (D3DDEVICE_CREATION_PARAMETERS){3, D3DDEVTYPE_REF, NULL, 0};
	return D3D_OK;
}

static union { void *all[17]; IDirect3D9Vtbl table; } direct3d_calls;
static union { void *all[119]; IDirect3DDevice9Vtbl table; } device_calls;
static IDirect3D9 own_direct3d = {&direct3d_calls.table};
static IDirect3DDevice9 own_device = {&device_calls.table};
static HRESULT WINAPI own_parent(IDirect3DDevice9 *self, IDirect3D9 **out) { return (void)self, *out = &own_direct3d, D3D_OK; }

static void make_card(void)
{
	for (int at = 0; at < ARRAYSIZE(direct3d_calls.all); ++at)
		direct3d_calls.all[at] = not_expected;
	for (int at = 0; at < ARRAYSIZE(device_calls.all); ++at)
		device_calls.all[at] = not_expected;
	direct3d_calls.table.QueryInterface = (void *)own_query;
	direct3d_calls.table.AddRef = direct3d_calls.table.Release = (void *)own_count;
	direct3d_calls.table.CheckDeviceFormat = own_format;
	device_calls.table.QueryInterface = (void *)own_query;
	device_calls.table.AddRef = device_calls.table.Release = (void *)own_count;
	device_calls.table.GetDeviceCaps = own_caps;
	device_calls.table.GetDisplayMode = own_mode;
	device_calls.table.GetCreationParameters = own_parameters;
	device_calls.table.GetDirect3D = own_parent;
	caps.DeviceType = D3DDEVTYPE_REF;
	caps.TextureCaps = D3DPTEXTURECAPS_CUBEMAP | D3DPTEXTURECAPS_VOLUMEMAP | D3DPTEXTURECAPS_MIPMAP | D3DPTEXTURECAPS_MIPCUBEMAP | D3DPTEXTURECAPS_MIPVOLUMEMAP;
	caps.MaxTextureWidth = 4096;
	caps.MaxTextureHeight = 2048;
	caps.MaxVolumeExtent = 512;
	caps.Caps2 = D3DCAPS2_CANAUTOGENMIPMAP | D3DCAPS2_DYNAMICTEXTURES;
}

/* ---- the questions ---- */

/* The formats that take the place of one the card does not have, each once those before it are gone too. */
static void replacements(void)
{
	for (int wanted = 0; wanted < ARRAYSIZE(formats); ++wanted) {
		memset(refused, 0, sizeof refused);
		refused[wanted] = TRUE;
		note("instead of %x:", formats[wanted]);
		for (int round = 0; round < ARRAYSIZE(formats); ++round) {
			D3DFORMAT format = formats[wanted];
			UINT at = 0;
			const HRESULT status = flat(&own_device, NULL, NULL, NULL, 0, &format, D3DPOOL_DEFAULT);
			if (FAILED(status)) {
				note(" end %x", (UINT)status);
				note(" %x", format);
				break;
			}
			note(" %x", format);
			while (at < ARRAYSIZE(formats) && formats[at] != format)
				++at;
			if (at == ARRAYSIZE(formats) || refused[at])
				break;
			refused[at] = TRUE;
		}
		note("\n");
	}
	memset(refused, 0, sizeof refused);
	static const D3DFORMAT odd[] = {0, (D3DFORMAT)-1, 1, 19, 53, 200, MAKEFOURCC('A', 'T', 'I', '2'), MAKEFOURCC('N', 'U', 'L', 'L'), D3DFMT_VERTEXDATA, D3DFMT_INDEX16,
		D3DFMT_MULTI2_ARGB8, D3DFMT_A1, D3DFMT_BINARYBUFFER, D3DFMT_D32_LOCKABLE, D3DFMT_S8_LOCKABLE};
	for (int at = 0; at < ARRAYSIZE(odd); ++at) {
		D3DFORMAT format = odd[at];
		const HRESULT status = flat(&own_device, NULL, NULL, NULL, 0, &format, D3DPOOL_DEFAULT);
		note("odd format %x: %x", odd[at], (UINT)status);
		note(" %x\n", format);
	}
	static const D3DFORMAT screens[] = {D3DFMT_R5G6B5, D3DFMT_X1R5G5B5, D3DFMT_A2R10G10B10};
	for (int at = 0; at < ARRAYSIZE(screens); ++at) {
		D3DFORMAT format = 0;
		screen = screens[at];
		const HRESULT status = flat(&own_device, NULL, NULL, NULL, 0, &format, D3DPOOL_DEFAULT);
		note("screen %x: %x", screens[at], (UINT)status);
		note(" %x\n", format);
	}
	screen = D3DFMT_X8R8G8B8;
}
