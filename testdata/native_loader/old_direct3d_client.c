/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Direct3D before its eighth version: the four interfaces of the device, their states and objects, and what they draw, as Windows' own library
 * answers with the device that draws without a card. */
#define COBJMACROS
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "old_direct3d_answers.inc"
#endif

enum { SIDE = 64 };

static HWND window;
static IDirectDraw7 *draw;
static IDirect3D7 *space;
static IDirectDrawSurface7 *target, *depth;
static IDirect3DDevice7 *device;

static int left(void *face) { return face ? (int)IUnknown_Release((IUnknown *)face) : -1; }
static DWORD bits(float value) { return *(DWORD *)&value; }
static int thousand(float value) { return (int)(value * 1000 + (value < 0 ? -0.5f : 0.5f)); }

/* The colour of a place, in steps wide enough for two ways of rounding. */
static void look(const char *name, int x, int y)
{
	DDSURFACEDESC2 about = {.dwSize = sizeof about};
	const HRESULT status = IDirectDrawSurface7_Lock(target, NULL, &about, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
	if (FAILED(status)) {
		note(" %s %x", name, (int)status);
		return;
	}
	const DWORD color = *(const DWORD *)((const BYTE *)about.lpSurface + y * about.lPitch + x * 4);
	IDirectDrawSurface7_Unlock(target, NULL);
	int levels[3];
	for (int part = 0; part < 3; ++part)
		levels[part] = ((int)(color >> (16 - part * 8) & 255) + 8) / 17;
	note(" %s %d,%d,%d", name, levels[0], levels[1], levels[2]);
}

static IDirectDrawSurface7 *surface(DWORD caps, DWORD width, DWORD height, DWORD levels, DWORD bit_count, DWORD red, DWORD green, DWORD blue, DWORD alpha)
{
	DDSURFACEDESC2 about = {.dwSize = sizeof about, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT, .dwWidth = width, .dwHeight = height, .ddsCaps.dwCaps = caps | DDSCAPS_SYSTEMMEMORY};
	about.ddpfPixelFormat = (DDPIXELFORMAT){.dwSize = sizeof(DDPIXELFORMAT), .dwFlags = caps & DDSCAPS_ZBUFFER ? DDPF_ZBUFFER : DDPF_RGB | (alpha ? DDPF_ALPHAPIXELS : 0)};
	about.ddpfPixelFormat.dwRGBBitCount = bit_count;
	about.ddpfPixelFormat.dwRBitMask = red;
	about.ddpfPixelFormat.dwGBitMask = green;
	about.ddpfPixelFormat.dwBBitMask = blue;
	about.ddpfPixelFormat.dwRGBAlphaBitMask = alpha;
	if (levels) {
		about.dwFlags |= DDSD_MIPMAPCOUNT;
		about.dwMipMapCount = levels;
	}
	IDirectDrawSurface7 *made = NULL;
	const HRESULT status = IDirectDraw7_CreateSurface(draw, &about, &made, NULL);
	if (FAILED(status))
		note(" surface %x", (int)status);
	return made;
}

static void paint(IDirectDrawSurface7 *on, DWORD color)
{
	DDBLTFX effects = {.dwSize = sizeof effects, .dwFillColor = color};
	IDirectDrawSurface7_Blt(on, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &effects);
}

/* ---- the object and its devices ---- */

static HRESULT CALLBACK seen_device(LPSTR about, LPSTR name, LPD3DDEVICEDESC7 caps, LPVOID context)
{
	note(" [%s %d]", name, IsEqualGUID(&caps->deviceGUID, &IID_IDirect3DRGBDevice));
	return D3DENUMRET_OK;
}
static HRESULT CALLBACK seen_old_device(GUID *id, LPSTR about, LPSTR name, D3DDEVICEDESC *card, D3DDEVICEDESC *other, LPVOID context)
{
	if (IsEqualGUID(id, &IID_IDirect3DRGBDevice))
		note(" [%s size %d %d flags %x %x model %d]", name, (int)card->dwSize, (int)other->dwSize, (int)card->dwFlags, (int)other->dwFlags, (int)other->dcmColorModel);
	return D3DENUMRET_OK;
}
static HRESULT CALLBACK seen_depth(DDPIXELFORMAT *format, void *context)
{
	note(" [%x %d %x]", (int)format->dwFlags, (int)format->dwZBufferBitDepth, (int)format->dwZBitMask);
	return D3DENUMRET_OK;
}
static HRESULT CALLBACK seen_texture(DDPIXELFORMAT *format, void *context)
{
	note(" [%x %d %x %x]", (int)format->dwFlags, (int)format->dwRGBBitCount, (int)format->dwRBitMask, (int)format->dwRGBAlphaBitMask);
	return D3DENUMRET_OK;
}

static void objects(void)
{
	static const struct { const char *name; const IID *iid; } faces[] = {{"one", &IID_IDirect3D}, {"two", &IID_IDirect3D2}, {"three", &IID_IDirect3D3}, {"seven", &IID_IDirect3D7}, {"device", &IID_IDirect3DDevice7}};
	for (int at = 0; at < (int)ARRAYSIZE(faces); ++at) {
		void *found = NULL, *back = NULL;
		note("space %s %x", faces[at].name, (int)IDirect3D7_QueryInterface(space, faces[at].iid, &found));
		note(" same %d", found == space);
		if (found) {
			note(" back %x", (int)IUnknown_QueryInterface((IUnknown *)found, &IID_IDirectDraw7, &back));
			note(" %d", back == draw);
			left(back);
		}
		left(found);
		note("\n");
	}
	note("devices %x", (int)IDirect3D7_EnumDevices(space, seen_device, NULL));
	note("\n");
	note("depths %x", (int)IDirect3D7_EnumZBufferFormats(space, &IID_IDirect3DRGBDevice, seen_depth, NULL));
	note("\n");
	D3DDEVICEDESC7 caps;
	note("caps %x", (int)IDirect3DDevice7_GetCaps(device, &caps));
	note(" guid %d stages %d textures %d lights %d planes %d side %d\n", IsEqualGUID(&caps.deviceGUID, &IID_IDirect3DRGBDevice), (int)caps.wMaxTextureBlendStages, (int)caps.wMaxSimultaneousTextures,
		(int)caps.dwMaxActiveLights, (int)caps.wMaxUserClipPlanes, (int)caps.dwMaxTextureWidth);
	note("device caps %x misc %x raster %x z %x source %x target %x\n", (int)caps.dwDevCaps, (int)caps.dpcTriCaps.dwMiscCaps, (int)caps.dpcTriCaps.dwRasterCaps, (int)caps.dpcTriCaps.dwZCmpCaps,
		(int)caps.dpcTriCaps.dwSrcBlendCaps, (int)caps.dpcTriCaps.dwDestBlendCaps);
	note("alpha %x shade %x texture %x filter %x blend %x address %x\n", (int)caps.dpcTriCaps.dwAlphaCmpCaps, (int)caps.dpcTriCaps.dwShadeCaps, (int)caps.dpcTriCaps.dwTextureCaps, (int)caps.dpcTriCaps.dwTextureFilterCaps,
		(int)caps.dpcTriCaps.dwTextureBlendCaps, (int)caps.dpcTriCaps.dwTextureAddressCaps);
	note("depth %x %x stencil %x vertex %x operations %x processing %x\n", (int)caps.dwDeviceRenderBitDepth, (int)caps.dwDeviceZBufferBitDepth, (int)caps.dwStencilCaps, (int)caps.dwFVFCaps, (int)caps.dwTextureOpCaps,
		(int)caps.dwVertexProcessingCaps);
	note("textures %x", (int)IDirect3DDevice7_EnumTextureFormats(device, seen_texture, NULL));
	note("\n");
	IDirect3DDevice7 *other = NULL;
	IDirectDrawSurface7 *const plain = surface(DDSCAPS_OFFSCREENPLAIN, 16, 16, 0, 32, 0xff0000, 0xff00, 0xff, 0);
	note("device on plain %x", (int)IDirect3D7_CreateDevice(space, &IID_IDirect3DRGBDevice, plain, &other));
	note(" %d nowhere %x", left(other), (int)IDirect3D7_CreateDevice(space, &IID_IDirect3DRGBDevice, NULL, &other));
	note(" odd %x\n", (int)IDirect3D7_CreateDevice(space, &IID_IDirect3D7, target, &other));
	left(plain);
	void *found = NULL;
	note("device to three %x", (int)IDirect3DDevice7_QueryInterface(device, &IID_IDirect3DDevice3, &found));
	note(" unknown %x", (int)IDirect3DDevice7_QueryInterface(device, &IID_IUnknown, &found));
	note(" same %d left %d\n", found == device, left(found));
	IDirectDrawSurface7 *now = NULL;
	note("target %x", (int)IDirect3DDevice7_GetRenderTarget(device, &now));
	note(" %d", now == target);
	left(now);
	IDirect3D7 *from = NULL;
	note(" space %x", (int)IDirect3DDevice7_GetDirect3D(device, &from));
	note(" %d\n", from == space);
	left(from);
}

/* ---- states ---- */

static void states(void)
{
	for (int state = 0; state < 155; ++state) {
		DWORD value = 0xabcdef;
		const HRESULT status = IDirect3DDevice7_GetRenderState(device, state, &value);
		note("state %d %x %x\n", state, (int)status, (int)value);
	}
	for (int stage = 0; stage < 3; ++stage)
		for (int state = 0; state < 26; ++state) {
			DWORD value = 0xabcdef;
			const HRESULT status = IDirect3DDevice7_GetTextureStageState(device, stage, state, &value);
			note("stage %d %d %x %x\n", stage, state, (int)status, (int)value);
		}
	DWORD value = 0;
	note("set odd %x", (int)IDirect3DDevice7_SetRenderState(device, 200, 1));
	note(" stage %x", (int)IDirect3DDevice7_SetTextureStageState(device, 8, D3DTSS_COLOROP, 1));
	note("\n");
	IDirect3DDevice7_SetTextureStageState(device, 0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
	IDirect3DDevice7_GetTextureStageState(device, 0, D3DTSS_ADDRESS, &value);
	note("address %d", (int)value);
	IDirect3DDevice7_SetTextureStageState(device, 0, D3DTSS_ADDRESS, D3DTADDRESS_MIRROR);
	IDirect3DDevice7_GetTextureStageState(device, 0, D3DTSS_ADDRESSU, &value);
	note(" %d", (int)value);
	IDirect3DDevice7_GetTextureStageState(device, 0, D3DTSS_ADDRESSV, &value);
	note(" %d\n", (int)value);
	IDirect3DDevice7_SetTextureStageState(device, 0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
	D3DVIEWPORT7 view = {0};
	note("view %x", (int)IDirect3DDevice7_GetViewport(device, &view));
	note(" %d %d %d %d %d %d", (int)view.dwX, (int)view.dwY, (int)view.dwWidth, (int)view.dwHeight, thousand(view.dvMinZ), thousand(view.dvMaxZ));
	view.dwX = 8;
	note(" too wide %x", (int)IDirect3DDevice7_SetViewport(device, &view));
	view = (D3DVIEWPORT7){4, 6, 20, 30, 0.25f, 0.5f};
	note(" set %x", (int)IDirect3DDevice7_SetViewport(device, &view));
	IDirect3DDevice7_GetViewport(device, &view);
	note(" %d %d %d %d %d %d\n", (int)view.dwX, (int)view.dwY, (int)view.dwWidth, (int)view.dwHeight, thousand(view.dvMinZ), thousand(view.dvMaxZ));
	view = (D3DVIEWPORT7){0, 0, SIDE, SIDE, 0, 1};
	IDirect3DDevice7_SetViewport(device, &view);
	D3DMATERIAL7 material;
	note("material %x", (int)IDirect3DDevice7_GetMaterial(device, &material));
	note(" %d %d %d %d\n", thousand(material.diffuse.r), thousand(material.ambient.a), thousand(material.specular.g), thousand(material.power));
	D3DLIGHT7 light = {0};
	WINBOOL on = 7;
	note("light %x", (int)IDirect3DDevice7_GetLight(device, 3, &light));
	note(" on %x", (int)IDirect3DDevice7_GetLightEnable(device, 3, &on));
	note(" enable %x", (int)IDirect3DDevice7_LightEnable(device, 3, TRUE));
	note(" on %x", (int)IDirect3DDevice7_GetLightEnable(device, 3, &on));
	note(" %d get %x", on, (int)IDirect3DDevice7_GetLight(device, 3, &light));
	note(" type %d %d %d %d", (int)light.dltType, thousand(light.dcvDiffuse.r), thousand(light.dcvDiffuse.a), thousand(light.dvDirection.z));
	light.dltType = 9;
	note(" odd %x\n", (int)IDirect3DDevice7_SetLight(device, 3, &light));
	IDirect3DDevice7_LightEnable(device, 3, FALSE);
	float plane[4] = {1, 2, 3, 4};
	note("plane %x", (int)IDirect3DDevice7_SetClipPlane(device, 5, plane));
	note(" sixth %x", (int)IDirect3DDevice7_SetClipPlane(device, 6, plane));
	plane[1] = 0;
	note(" get %x", (int)IDirect3DDevice7_GetClipPlane(device, 5, plane));
	note(" %d\n", thousand(plane[1]));
	D3DMATRIX matrix;
	for (int state = 0; state < 26; ++state) {
		memset(&matrix, 0, sizeof matrix);
		note("transform %d %x", state, (int)IDirect3DDevice7_GetTransform(device, state, &matrix));
		note(" %d %d\n", thousand(matrix._11), thousand(matrix._12));
	}
}

static void blocks(void)
{
	DWORD name = 0, other = 0, value = 0;
	note("begin %x", (int)IDirect3DDevice7_BeginStateBlock(device));
	note(" again %x", (int)IDirect3DDevice7_BeginStateBlock(device));
	note(" set %x", (int)IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_AMBIENT, 0x123456));
	IDirect3DDevice7_GetRenderState(device, D3DRENDERSTATE_AMBIENT, &value);
	note(" now %x", (int)value);
	note(" apply inside %x", (int)IDirect3DDevice7_ApplyStateBlock(device, 1));
	note(" create inside %x", (int)IDirect3DDevice7_CreateStateBlock(device, D3DSBT_ALL, &other));
	note(" end %x", (int)IDirect3DDevice7_EndStateBlock(device, &name));
	note(" named %d again %x\n", name != 0, (int)IDirect3DDevice7_EndStateBlock(device, &other));
	IDirect3DDevice7_GetRenderState(device, D3DRENDERSTATE_AMBIENT, &value);
	note("before %x", (int)value);
	note(" apply %x", (int)IDirect3DDevice7_ApplyStateBlock(device, name));
	IDirect3DDevice7_GetRenderState(device, D3DRENDERSTATE_AMBIENT, &value);
	note(" now %x", (int)value);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_AMBIENT, 0x777);
	note(" capture %x", (int)IDirect3DDevice7_CaptureStateBlock(device, name));
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_AMBIENT, 0);
	IDirect3DDevice7_ApplyStateBlock(device, name);
	IDirect3DDevice7_GetRenderState(device, D3DRENDERSTATE_AMBIENT, &value);
	note(" now %x", (int)value);
	note(" delete %x", (int)IDirect3DDevice7_DeleteStateBlock(device, name));
	note(" again %x", (int)IDirect3DDevice7_DeleteStateBlock(device, name));
	note(" apply %x\n", (int)IDirect3DDevice7_ApplyStateBlock(device, name));
	for (int kind = 0; kind < 5; ++kind) {
		name = 0;
		const HRESULT status = IDirect3DDevice7_CreateStateBlock(device, kind, &name);
		note("block %d %x", kind, (int)status);
		if (SUCCEEDED(status)) {
			/* Which kinds of states each of them holds. */
			IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_AMBIENT, 1);
			IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ALPHAREF, 1);
			IDirect3DDevice7_SetTextureStageState(device, 1, D3DTSS_COLOROP, D3DTOP_ADD);
			IDirect3DDevice7_SetTextureStageState(device, 1, D3DTSS_TEXCOORDINDEX, 3);
			IDirect3DDevice7_ApplyStateBlock(device, name);
			IDirect3DDevice7_GetRenderState(device, D3DRENDERSTATE_AMBIENT, &value);
			note(" %x", (int)value);
			IDirect3DDevice7_GetRenderState(device, D3DRENDERSTATE_ALPHAREF, &value);
			note(" %x", (int)value);
			IDirect3DDevice7_GetTextureStageState(device, 1, D3DTSS_COLOROP, &value);
			note(" %x", (int)value);
			IDirect3DDevice7_GetTextureStageState(device, 1, D3DTSS_TEXCOORDINDEX, &value);
			note(" %x", (int)value);
			IDirect3DDevice7_DeleteStateBlock(device, name);
		}
		note("\n");
		IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_AMBIENT, 0);
		IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ALPHAREF, 0);
		IDirect3DDevice7_SetTextureStageState(device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		IDirect3DDevice7_SetTextureStageState(device, 1, D3DTSS_TEXCOORDINDEX, 1);
	}
}

/* ---- drawing with the seventh version ---- */

typedef struct { float x, y, z, w; DWORD color, special; float u, v; } placed;
typedef struct { float x, y, z; DWORD color; } colored;
typedef struct { float x, y, z, nx, ny, nz; } facing;

static void corners(placed *out, float z, DWORD color)
{
	static const float at[4][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
	for (int corner = 0; corner < 4; ++corner)
		out[corner] = (placed){8 + 48 * at[corner][0], 8 + 48 * at[corner][1], z, 1, color, 0, at[corner][0], at[corner][1]};
}
static HRESULT square(float z, DWORD color)
{
	placed all[4];
	corners(all, z, color);
	return IDirect3DDevice7_DrawPrimitive(device, D3DPT_TRIANGLESTRIP, D3DFVF_TLVERTEX, all, 4, 0);
}
static void fresh(void) { IDirect3DDevice7_Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000, 1, 0); }

static void drawing(void)
{
	D3DRECT part = {{4}, {4}, {12}, {12}};
	note("clear %x", (int)IDirect3DDevice7_Clear(device, 0, NULL, D3DCLEAR_TARGET, 0x336699, 1, 0));
	note(" part %x", (int)IDirect3DDevice7_Clear(device, 1, &part, D3DCLEAR_TARGET, 0xff0000, 1, 0));
	look("inside", 5, 5);
	look("outside", 20, 20);
	note(" stencil %x\n", (int)IDirect3DDevice7_Clear(device, 0, NULL, D3DCLEAR_STENCIL, 0, 1, 0));
	note("end early %x", (int)IDirect3DDevice7_EndScene(device));
	note(" begin %x", (int)IDirect3DDevice7_BeginScene(device));
	note(" again %x\n", (int)IDirect3DDevice7_BeginScene(device));
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
	fresh();
	note("square %x", (int)square(0.5f, 0xff00ff00));
	look("inside", 32, 32);
	look("beyond", 7, 7);
	look("last", 55, 55);
	note("\n");
	note("behind %x", (int)square(0.75f, 0xffff0000));
	look("inside", 32, 32);
	note(" before %x", (int)square(0.25f, 0xff0000ff));
	look("inside", 32, 32);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ZENABLE, FALSE);
	note(" without depth %x", (int)square(0.75f, 0xffff0000));
	look("inside", 32, 32);
	note("\n");
	/* Vertices in the world: a triangle whose third corner lies behind the eye. */
	const colored world[] = {{-1, -1, 0.5f, 0xffff0000}, {-1, 1, 0.5f, 0xffff0000}, {1, 1, 0.5f, 0xffff0000}, {1, -1, 0.5f, 0xffff0000}};
	const WORD indices[] = {0, 1, 2, 0, 2, 3};
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_LIGHTING, FALSE);
	fresh();
	note("world %x", (int)IDirect3DDevice7_DrawPrimitive(device, D3DPT_TRIANGLEFAN, D3DFVF_XYZ | D3DFVF_DIFFUSE, (void *)world, 3, 0));
	look("upper", 16, 16);
	look("lower", 48, 48);
	note(" indexed %x", (int)IDirect3DDevice7_DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE, (void *)world, 4, (WORD *)indices, 6, 0));
	look("lower", 48, 48);
	note(" none %x", (int)IDirect3DDevice7_DrawPrimitive(device, D3DPT_TRIANGLEFAN, D3DFVF_XYZ | D3DFVF_DIFFUSE, (void *)world, 0, 0));
	note(" no place %x\n", (int)IDirect3DDevice7_DrawPrimitive(device, D3DPT_TRIANGLEFAN, D3DFVF_DIFFUSE, (void *)world, 3, 0));
	/* The same in arrays apart. */
	float places[4][3];
	DWORD colors[4];
	for (int at = 0; at < 4; ++at) {
		memcpy(places[at], &world[at], sizeof places[at]);
		colors[at] = 0xffffff00;
	}
	D3DDRAWPRIMITIVESTRIDEDDATA apart = {.position = {places, 12}, .diffuse = {colors, 4}};
	fresh();
	note("apart %x", (int)IDirect3DDevice7_DrawPrimitiveStrided(device, D3DPT_TRIANGLEFAN, D3DFVF_XYZ | D3DFVF_DIFFUSE, &apart, 4, 0));
	look("lower", 48, 48);
	note("\n");
	/* Lights. */
	const facing lit[] = {{-1, -1, 0.5f, 0, 0, -1}, {-1, 1, 0.5f, 0, 0, -1}, {1, 1, 0.5f, 0, 0, -1}, {1, -1, 0.5f, 0, 0, -1}};
	D3DMATERIAL7 material = {.diffuse = {{1}, {0.5f}, {1}, {1}}, .ambient = {{1}, {1}, {1}, {1}}, .emissive = {{0}, {0}, {0.25f}, {0}}};
	D3DLIGHT7 light = {.dltType = D3DLIGHT_DIRECTIONAL, .dcvDiffuse = {{1}, {1}, {0}, {0}}, .dvDirection = {{0}, {0}, {1}}};
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_LIGHTING, TRUE);
	IDirect3DDevice7_SetMaterial(device, &material);
	IDirect3DDevice7_SetLight(device, 0, &light);
	IDirect3DDevice7_LightEnable(device, 0, TRUE);
	fresh();
	note("lit %x", (int)IDirect3DDevice7_DrawPrimitive(device, D3DPT_TRIANGLEFAN, D3DFVF_XYZ | D3DFVF_NORMAL, (void *)lit, 4, 0));
	look("lower", 48, 48);
	light.dvDirection.z = -1;
	IDirect3DDevice7_SetLight(device, 0, &light);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_AMBIENT, 0x004000);
	IDirect3DDevice7_DrawPrimitive(device, D3DPT_TRIANGLEFAN, D3DFVF_XYZ | D3DFVF_NORMAL, (void *)lit, 4, 0);
	look("from behind", 48, 48);
	light = (D3DLIGHT7){.dltType = D3DLIGHT_POINT, .dcvDiffuse = {{1}, {1}, {1}, {0}}, .dvPosition = {{0}, {0}, {-1}}, .dvRange = 100, .dvAttenuation0 = 1};
	IDirect3DDevice7_SetLight(device, 0, &light);
	IDirect3DDevice7_DrawPrimitive(device, D3DPT_TRIANGLEFAN, D3DFVF_XYZ | D3DFVF_NORMAL, (void *)lit, 4, 0);
	look("point", 32, 32);
	note("\n");
	IDirect3DDevice7_LightEnable(device, 0, FALSE);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_AMBIENT, 0);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_LIGHTING, FALSE);
	/* Blending. */
	fresh();
	square(0.5f, 0xff0000ff);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
	square(0.5f, 0x99ff0000);
	note("blend");
	look("inside", 32, 32);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_FOGENABLE, TRUE);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_FOGCOLOR, 0x00ff00);
	square(0.5f, 0xffff0000);
	look("fog", 32, 32);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_FOGENABLE, FALSE);
	note("\n");
	note("end %x\n", (int)IDirect3DDevice7_EndScene(device));
}

static void textures(void)
{
	IDirectDrawSurface7 *const texture = surface(DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX, 16, 16, 2, 32, 0xff0000, 0xff00, 0xff, 0xff000000), *found = NULL;
	IDirectDrawSurface7 *const five = surface(DDSCAPS_TEXTURE, 16, 16, 0, 16, 0xf800, 0x7e0, 0x1f, 0);
	RECT half = {0, 0, 8, 16};
	DDBLTFX effects = {.dwSize = sizeof effects, .dwFillColor = 0xffffffff};
	paint(texture, 0x99ff0000);
	IDirectDrawSurface7_Blt(texture, &half, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &effects);
	note("texture %x", (int)IDirect3DDevice7_SetTexture(device, 0, texture));
	note(" get %x", (int)IDirect3DDevice7_GetTexture(device, 0, &found));
	note(" %d left %d", found == texture, left(found));
	note(" target as texture %x", (int)IDirect3DDevice7_SetTexture(device, 0, target));
	IDirect3DDevice7_SetTexture(device, 0, texture);
	DWORD passes = 9;
	note(" validate %x", (int)IDirect3DDevice7_ValidateDevice(device, &passes));
	note(" %d\n", (int)passes);
	IDirect3DDevice7_BeginScene(device);
	fresh();
	square(0.5f, 0xff00ffff);
	note("modulate");
	look("one", 16, 32);
	look("two", 48, 32);
	IDirect3DDevice7_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	square(0.5f, 0xff00ffff);
	note(" select");
	look("one", 16, 32);
	look("two", 48, 32);
	IDirect3DDevice7_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_BLENDTEXTUREALPHA);
	square(0.5f, 0xff00ff00);
	note(" blend");
	look("two", 48, 32);
	IDirect3DDevice7_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
	/* The alpha of the texture is that of the pixel. */
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ALPHAREF, 0xc0);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
	fresh();
	square(0.5f, 0xffffffff);
	note(" alpha");
	look("one", 16, 32);
	look("two", 48, 32);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
	note("\n");
	/* A colour that is seen through. */
	DDCOLORKEY key = {0xf800, 0xf800};
	paint(five, 0xf800);
	effects.dwFillColor = 0x7e0;
	IDirectDrawSurface7_Blt(five, &half, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &effects);
	IDirect3DDevice7_SetTexture(device, 0, five);
	fresh();
	square(0.5f, 0xffffffff);
	note("sixteen");
	look("one", 16, 32);
	look("two", 48, 32);
	note(" key %x", (int)IDirectDrawSurface7_SetColorKey(five, DDCKEY_SRCBLT, &key));
	fresh();
	square(0.5f, 0xffffffff);
	look("off", 48, 32);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_COLORKEYENABLE, TRUE);
	fresh();
	square(0.5f, 0xffffffff);
	look("one", 16, 32);
	look("on", 48, 32);
	IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_COLORKEYENABLE, FALSE);
	note("\n");
	/* A program writes while the texture is in use. */
	paint(five, 0x1f);
	fresh();
	square(0.5f, 0xffffffff);
	note("written");
	look("one", 16, 32);
	IDirect3DDevice7_SetTexture(device, 0, NULL);
	square(0.5f, 0xff8000ff);
	look("none", 16, 32);
	note("\n");
	IDirect3DDevice7_EndScene(device);
	IDirectDrawSurface7 *const empty = surface(DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX, 16, 16, 2, 32, 0xff0000, 0xff00, 0xff, 0xff000000);
	POINT place = {4, 4};
	RECT part = {8, 0, 12, 4};
	paint(empty, 0);
	note("load %x", (int)IDirect3DDevice7_Load(device, empty, &place, texture, &part, 0));
	DDSURFACEDESC2 about = {.dwSize = sizeof about};
	IDirectDrawSurface7_Lock(empty, NULL, &about, DDLOCK_WAIT, NULL);
	const DWORD *const row = (const DWORD *)((const BYTE *)about.lpSurface + 5 * about.lPitch);
	note(" %x %x %x %x", (int)row[3], (int)row[4], (int)row[7], (int)row[8]);
	IDirectDrawSurface7_Unlock(empty, NULL);
	note(" other format %x", (int)IDirect3DDevice7_Load(device, five, NULL, texture, NULL, 0));
	note(" preload %x\n", (int)IDirect3DDevice7_PreLoad(device, texture));
	note("left %d", left(empty));
	note(" %d", left(texture));
	note(" %d\n", left(five));
}

static void buffers(void)
{
	D3DVERTEXBUFFERDESC about = {.dwSize = sizeof about, .dwCaps = D3DVBCAPS_SYSTEMMEMORY, .dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE, .dwNumVertices = 4}, seen;
	IDirect3DVertexBuffer7 *from = NULL, *to = NULL;
	colored *all = NULL;
	DWORD size = 0;
	note("buffer %x", (int)IDirect3D7_CreateVertexBuffer(space, &about, &from, 0));
	note(" lock %x", (int)IDirect3DVertexBuffer7_Lock(from, DDLOCK_WAIT, (void **)&all, &size));
	note(" size %d", (int)size);
	const colored world[] = {{-0.5f, -0.5f, 0.5f, 0xffff0000}, {-0.5f, 0.5f, 0.5f, 0xffff0000}, {0.5f, 0.5f, 0.5f, 0xffff0000}, {0.5f, -0.5f, 0.5f, 0xffff0000}};
	memcpy(all, world, sizeof world);
	note(" draw locked %x", (int)IDirect3DDevice7_DrawPrimitiveVB(device, D3DPT_TRIANGLEFAN, from, 0, 4, 0));
	note(" unlock %x", (int)IDirect3DVertexBuffer7_Unlock(from));
	note(" again %x\n", (int)IDirect3DVertexBuffer7_Unlock(from));
	seen.dwSize = sizeof seen;
	note("about %x", (int)IDirect3DVertexBuffer7_GetVertexBufferDesc(from, &seen));
	note(" %x %x %d\n", (int)seen.dwCaps, (int)seen.dwFVF, (int)seen.dwNumVertices);
	IDirect3DDevice7_BeginScene(device);
	fresh();
	note("draw %x", (int)IDirect3DDevice7_DrawPrimitiveVB(device, D3DPT_TRIANGLEFAN, from, 0, 4, 0));
	look("inside", 32, 32);
	look("outside", 10, 10);
	WORD indices[] = {0, 1, 2};
	fresh();
	note(" indexed %x", (int)IDirect3DDevice7_DrawIndexedPrimitiveVB(device, D3DPT_TRIANGLELIST, from, 0, 4, indices, 3, 0));
	look("upper", 24, 24);
	look("lower", 40, 40);
	note(" beyond %x\n", (int)IDirect3DDevice7_DrawPrimitiveVB(device, D3DPT_TRIANGLEFAN, from, 2, 4, 0));
	IDirect3DDevice7_EndScene(device);
	about.dwFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
	note("placed %x", (int)IDirect3D7_CreateVertexBuffer(space, &about, &to, 0));
	note(" work %x", (int)IDirect3DVertexBuffer7_ProcessVertices(to, D3DVOP_TRANSFORM, 0, 4, from, 0, device, 0));
	float *places = NULL;
	IDirect3DVertexBuffer7_Lock(to, DDLOCK_WAIT | DDLOCK_READONLY, (void **)&places, NULL);
	for (int vertex = 0; vertex < 4 && places; ++vertex, places += 5)
		note(" [%d %d %d %d %x]", thousand(places[0]), thousand(places[1]), thousand(places[2]), thousand(places[3]), (int)*(DWORD *)&places[4]);
	IDirect3DVertexBuffer7_Unlock(to);
	note(" no work %x", (int)IDirect3DVertexBuffer7_ProcessVertices(to, 0, 0, 4, from, 0, device, 0));
	note(" to world %x\n", (int)IDirect3DVertexBuffer7_ProcessVertices(from, D3DVOP_TRANSFORM, 0, 4, from, 0, device, 0));
	note("optimize %x", (int)IDirect3DVertexBuffer7_Optimize(from, device, 0));
	note(" again %x", (int)IDirect3DVertexBuffer7_Optimize(from, device, 0));
	note(" lock %x\n", (int)IDirect3DVertexBuffer7_Lock(from, DDLOCK_WAIT, (void **)&all, &size));
	about.dwNumVertices = 0;
	note("empty %x", (int)IDirect3D7_CreateVertexBuffer(space, &about, &from, 0));
	about.dwNumVertices = 4;
	about.dwFVF = D3DFVF_DIFFUSE;
	note(" no place %x\n", (int)IDirect3D7_CreateVertexBuffer(space, &about, &from, 0));
	note("left %d\n", left(to));
	D3DVECTOR centers[] = {{{0}, {0}, {0.5f}}, {{5}, {0}, {0.5f}}, {{1}, {0}, {0.5f}}, {{0}, {0}, {-3}}};
	float radii[] = {0.25f, 0.25f, 0.25f, 0.25f};
	DWORD seen_balls[4] = {0};
	note("balls %x", (int)IDirect3DDevice7_ComputeSphereVisibility(device, centers, radii, 4, 0, seen_balls));
	note(" %x %x %x %x\n", (int)seen_balls[0], (int)seen_balls[1], (int)seen_balls[2], (int)seen_balls[3]);
}

/* ---- the third version, with viewports, lights and materials ---- */

static IDirectDraw *older;

/* The versions before the seventh hang on an object of the first function that makes one. */
static BOOL make_older(void)
{
	IDirectDraw7 *seven = NULL;
	note("older %x", (int)DirectDrawCreate(NULL, &older, NULL));
	note(" seven %x", (int)IDirectDraw_QueryInterface(older, &IID_IDirectDraw7, (void **)&seven));
	note(" level %x", (int)IDirectDraw_SetCooperativeLevel(older, window, DDSCL_NORMAL));
	draw = seven;
	target = surface(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE, SIDE, SIDE, 0, 32, 0xff0000, 0xff00, 0xff, 0);
	depth = surface(DDSCAPS_ZBUFFER, SIDE, SIDE, 0, 16, 0, 0xffff, 0, 0);
	note(" depth %x\n", (int)IDirectDrawSurface7_AddAttachedSurface(target, depth));
	return target && depth;
}
static void drop_older(void)
{
	note("older depth %d", left(depth));
	note(" target %d", left(target));
	note(" seven %d", left(draw));
	note(" one %d\n", left(older));
}

static void old_objects(void)
{
	static const struct { const char *name; const IID *iid; } faces[] = {{"one", &IID_IDirect3D}, {"two", &IID_IDirect3D2}, {"three", &IID_IDirect3D3}, {"seven", &IID_IDirect3D7}};
	for (int at = 0; at < (int)ARRAYSIZE(faces); ++at) {
		void *found = NULL, *back = NULL;
		note("old space %s %x", faces[at].name, (int)IDirectDraw_QueryInterface(older, faces[at].iid, &found));
		if (found)
			note(" back %x %d", (int)IUnknown_QueryInterface((IUnknown *)found, &IID_IDirectDraw, &back), back == older);
		left(back);
		note(" left %d\n", left(found));
	}
	IDirect3D3 *third = NULL;
	IDirectDraw_QueryInterface(older, &IID_IDirect3D3, (void **)&third);
	if (third) {
		note("old devices %x", (int)IDirect3D3_EnumDevices(third, seen_old_device, NULL));
		note("\n");
		D3DFINDDEVICESEARCH search = {.dwSize = sizeof search, .dwFlags = D3DFDS_GUID, .guid = IID_IDirect3DRGBDevice};
		D3DFINDDEVICERESULT result = {.dwSize = sizeof result};
		note("find %x", (int)IDirect3D3_FindDevice(third, &search, &result));
		note(" %d size %d", IsEqualGUID(&result.guid, &IID_IDirect3DRGBDevice), (int)result.dwSize);
		search.dwFlags = D3DFDS_COLORMODEL;
		search.dcmColorModel = D3DCOLOR_RGB;
		result.dwSize = sizeof result;
		note(" model %x", (int)IDirect3D3_FindDevice(third, &search, &result));
		search.dwSize = 4;
		note(" short %x\n", (int)IDirect3D3_FindDevice(third, &search, &result));
	}
	left(third);
}

static void third(void)
{
	IDirect3D3 *old = NULL;
	IDirect3DDevice3 *on = NULL;
	IDirectDrawSurface4 *four = NULL;
	IDirect3DViewport3 *view = NULL, *found = NULL;
	IDirect3DMaterial3 *material = NULL;
	IDirect3DLight *light = NULL, *next = NULL;
	IDirectDraw_QueryInterface(older, &IID_IDirect3D3, (void **)&old);
	IDirectDrawSurface7_QueryInterface(target, &IID_IDirectDrawSurface4, (void **)&four);
	note("three %x", (int)IDirect3D3_CreateDevice(old, &IID_IDirect3DRGBDevice, four, &on, NULL));
	if (!on) {
		note("\n");
		return;
	}
	void *other = NULL;
	note(" two %x", (int)IDirect3DDevice3_QueryInterface(on, &IID_IDirect3DDevice2, &other));
	left(other);
	other = NULL;
	note(" seven %x", (int)IDirect3DDevice3_QueryInterface(on, &IID_IDirect3DDevice7, &other));
	left(other);
	note(" one %x\n", (int)IDirect3DDevice3_QueryInterface(on, &IID_IDirect3DDevice, &other));
	left(other);
	for (int state = 0; state < 155; ++state) {
		DWORD value = 0xabcdef;
		const HRESULT status = IDirect3DDevice3_GetRenderState(on, state, &value);
		note("old state %d %x %x\n", state, (int)status, (int)value);
	}
	for (int state = 0; state < 10; ++state) {
		DWORD value = 0xabcdef;
		const HRESULT status = IDirect3DDevice3_GetLightState(on, state, &value);
		note("light state %d %x %x\n", state, (int)status, (int)value);
	}
	for (int state = 1; state < 25; ++state) {
		DWORD value = 0xabcdef;
		const HRESULT status = IDirect3DDevice3_GetTextureStageState(on, 0, state, &value);
		note("old stage %d %x %x\n", state, (int)status, (int)value);
	}
	D3DVIEWPORT2 about = {sizeof about, 0, 0, SIDE, SIDE, -1, 1, 2, 2, 0, 1}, back = {.dwSize = sizeof back};
	D3DVIEWPORT first = {.dwSize = sizeof first};
	note("view %x", (int)IDirect3D3_CreateViewport(old, &view, NULL));
	note(" set early %x", (int)IDirect3DViewport3_SetViewport2(view, &about));
	note(" current %x", (int)IDirect3DDevice3_GetCurrentViewport(on, &found));
	note(" use early %x", (int)IDirect3DDevice3_SetCurrentViewport(on, view));
	note(" add %x", (int)IDirect3DDevice3_AddViewport(on, view));
	note(" again %x", (int)IDirect3DDevice3_AddViewport(on, view));
	note(" get %x", (int)IDirect3DViewport3_GetViewport2(view, &back));
	note(" set %x", (int)IDirect3DViewport3_SetViewport2(view, &about));
	note(" old %x", (int)IDirect3DViewport3_GetViewport(view, &first));
	note(" %d %d %d %d", thousand(first.dvScaleX), thousand(first.dvScaleY), thousand(first.dvMaxX), thousand(first.dvMaxY));
	note(" use %x", (int)IDirect3DDevice3_SetCurrentViewport(on, view));
	note(" next %x", (int)IDirect3DDevice3_NextViewport(on, NULL, &found, D3DNEXT_HEAD));
	note(" %d\n", found == view);
	left(found);
	first = (D3DVIEWPORT){sizeof first, 0, 0, SIDE, SIDE, 16, 8, 1, 1, 0, 1};
	note("first %x", (int)IDirect3DViewport3_SetViewport(view, &first));
	back.dwSize = sizeof back;
	note(" get %x", (int)IDirect3DViewport3_GetViewport2(view, &back));
	note(" %d %d %d %d\n", thousand(back.dvClipX), thousand(back.dvClipY), thousand(back.dvClipWidth), thousand(back.dvClipHeight));
	IDirect3DViewport3_SetViewport2(view, &about);
	/* The background. */
	D3DMATERIAL colors = {.dwSize = sizeof colors, .diffuse = {{1}, {0.5f}, {0}, {1}}};
	D3DMATERIALHANDLE name = 0;
	D3DRECT all = {{0}, {0}, {SIDE}, {SIDE}};
	WINBOOL valid = 5;
	note("material %x", (int)IDirect3D3_CreateMaterial(old, &material, NULL));
	note(" set %x", (int)IDirect3DMaterial3_SetMaterial(material, &colors));
	note(" name %x", (int)IDirect3DMaterial3_GetHandle(material, on, &name));
	note(" %d clear %x", name != 0, (int)IDirect3DViewport3_Clear(view, 1, &all, D3DCLEAR_TARGET));
	look("without", 32, 32);
	note(" background %x", (int)IDirect3DViewport3_SetBackground(view, name));
	note(" clear %x", (int)IDirect3DViewport3_Clear(view, 1, &all, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER));
	look("with", 32, 32);
	D3DMATERIALHANDLE set = 0;
	note(" get %x", (int)IDirect3DViewport3_GetBackground(view, &set, &valid));
	note(" %d %d", set == name, valid);
	note(" second %x", (int)IDirect3DViewport3_Clear2(view, 1, &all, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x0000ff, 1, 0));
	look("second", 32, 32);
	note(" none %x\n", (int)IDirect3DViewport3_Clear2(view, 0, NULL, D3DCLEAR_TARGET, 0xff, 1, 0));
	/* A light, and vertices of the world with it, without it, and without a material. */
	const D3DVERTEX world[] = {{{-1}, {-1}, {0.5f}, {0}, {0}, {-1}, {0}, {0}}, {{-1}, {1}, {0.5f}, {0}, {0}, {-1}, {0}, {1}}, {{1}, {1}, {0.5f}, {0}, {0}, {-1}, {1}, {1}}, {{1}, {-1}, {0.5f}, {0}, {0}, {-1}, {1}, {0}}};
	IDirect3DDevice3_SetRenderState(on, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
	note("scene %x", (int)IDirect3DDevice3_BeginScene(on));
	note(" plain %x", (int)IDirect3DDevice3_DrawPrimitive(on, D3DPT_TRIANGLEFAN, D3DFVF_VERTEX, (void *)world, 4, 0));
	look("plain", 32, 32);
	note(" state %x", (int)IDirect3DDevice3_SetLightState(on, D3DLIGHTSTATE_MATERIAL, name));
	IDirect3DDevice3_DrawPrimitive(on, D3DPT_TRIANGLEFAN, D3DFVF_VERTEX, (void *)world, 4, 0);
	look("dark", 32, 32);
	D3DLIGHT2 lamp = {.dwSize = sizeof lamp, .dltType = D3DLIGHT_DIRECTIONAL, .dcvColor = {{1}, {1}, {1}, {0}}, .dvDirection = {{0}, {0}, {1}}, .dwFlags = D3DLIGHT_ACTIVE};
	note(" light %x", (int)IDirect3D3_CreateLight(old, &light, NULL));
	note(" set %x", (int)IDirect3DLight_SetLight(light, (D3DLIGHT *)&lamp));
	note(" add %x", (int)IDirect3DViewport3_AddLight(view, light));
	note(" again %x", (int)IDirect3DViewport3_AddLight(view, light));
	IDirect3DDevice3_DrawPrimitive(on, D3DPT_TRIANGLEFAN, D3DFVF_VERTEX, (void *)world, 4, 0);
	look("lit", 32, 32);
	IDirect3DDevice3_DrawPrimitive(on, D3DPT_TRIANGLEFAN, D3DFVF_VERTEX, (void *)world, 4, D3DDP_DONOTLIGHT);
	look("unlit", 32, 32);
	colors.diffuse.g = 1;
	IDirect3DMaterial3_SetMaterial(material, &colors);
	IDirect3DDevice3_DrawPrimitive(on, D3DPT_TRIANGLEFAN, D3DFVF_VERTEX, (void *)world, 4, 0);
	look("changed", 32, 32);
	lamp.dwFlags = 0;
	IDirect3DLight_SetLight(light, (D3DLIGHT *)&lamp);
	IDirect3DDevice3_DrawPrimitive(on, D3DPT_TRIANGLEFAN, D3DFVF_VERTEX, (void *)world, 4, 0);
	look("off", 32, 32);
	note("\n");
	/* A volume that shows half of the world. */
	about.dvClipX = 0;
	about.dvClipWidth = 2;
	note("volume %x", (int)IDirect3DViewport3_SetViewport2(view, &about));
	IDirect3DViewport3_Clear2(view, 1, &all, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0);
	IDirect3DDevice3_DrawPrimitive(on, D3DPT_TRIANGLEFAN, D3DFVF_VERTEX, (void *)world, 4, D3DDP_DONOTLIGHT);
	look("left", 16, 32);
	look("right", 48, 32);
	const D3DVERTEX in[] = {{{0.5f}, {0.5f}, {0.5f}}, {{-0.5f}, {0}, {0.5f}}, {{1}, {0}, {0.25f}}};
	float out[3][8] = {{0}};
	D3DHVERTEX places[3] = {{0}};
	D3DTRANSFORMDATA data = {.dwSize = sizeof data, .lpIn = (void *)in, .dwInSize = sizeof in[0], .lpOut = out, .dwOutSize = sizeof out[0], .lpHOut = places};
	DWORD outside = 99;
	note(" transform %x", (int)IDirect3DViewport3_TransformVertices(view, 3, &data, D3DTRANSFORM_CLIPPED, &outside));
	note(" outside %x clip %x %x %x", (int)outside, (int)data.dwClip, (int)data.dwClipUnion, (int)data.dwClipIntersection);
	for (int at = 0; at < 3; ++at)
		note(" [%x %d %d %d %d]", (int)places[at].dwFlags, thousand(out[at][0]), thousand(out[at][1]), thousand(out[at][2]), thousand(out[at][3]));
	note(" unclipped %x", (int)IDirect3DViewport3_TransformVertices(view, 3, &data, D3DTRANSFORM_UNCLIPPED, &outside));
	for (int at = 0; at < 3; ++at)
		note(" [%d %d %d]", thousand(out[at][0]), thousand(out[at][1]), thousand(out[at][2]));
	note(" no way %x\n", (int)IDirect3DViewport3_TransformVertices(view, 3, &data, 0, &outside));
	/* One vertex after the other. */
	D3DTLVERTEX corner = {{4}, {4}, {0.5f}, {1}, {0xff00ff00}, {0}, {0}, {0}};
	note("open %x", (int)IDirect3DDevice3_Begin(on, D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, 0));
	note(" again %x", (int)IDirect3DDevice3_Begin(on, D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, 0));
	IDirect3DDevice3_Vertex(on, &corner);
	corner.sx = 60;
	IDirect3DDevice3_Vertex(on, &corner);
	corner.sy = 60;
	note(" vertex %x", (int)IDirect3DDevice3_Vertex(on, &corner));
	note(" close %x", (int)IDirect3DDevice3_End(on, 0));
	look("inside", 48, 16);
	note(" again %x\n", (int)IDirect3DDevice3_End(on, 0));
	IDirect3DDevice3_EndScene(on);
	note("lights %x", (int)IDirect3DViewport3_NextLight(view, NULL, &next, D3DNEXT_HEAD));
	note(" %d", next == light);
	left(next);
	next = NULL;
	note(" next %x", (int)IDirect3DViewport3_NextLight(view, light, &next, D3DNEXT_NEXT));
	note(" delete %x", (int)IDirect3DViewport3_DeleteLight(view, light));
	note(" again %x\n", (int)IDirect3DViewport3_DeleteLight(view, light));
	note("delete view %x", (int)IDirect3DDevice3_DeleteViewport(on, view));
	note(" again %x", (int)IDirect3DDevice3_DeleteViewport(on, view));
	note(" left light %d", left(light));
	note(" view %d", left(view));
	note(" material %d", left(material));
	note(" device %d\n", left(on));
	left(four);
	left(old);
}

/* ---- the first version, whose device is asked of the surface ---- */

static BYTE *instruction(BYTE *at, BYTE operation, BYTE size, WORD count, const void *arguments)
{
	*(D3DINSTRUCTION *)at = (D3DINSTRUCTION){operation, size, count};
	if (size * count)
		memcpy(at + sizeof(D3DINSTRUCTION), arguments, size * count);
	return at + sizeof(D3DINSTRUCTION) + size * count;
}

static void first(void)
{
	IDirect3D *old = NULL;
	IDirect3DDevice *on = NULL;
	IDirectDrawSurface *one = NULL;
	IDirect3DViewport *view = NULL;
	IDirect3DMaterial *material = NULL;
	IDirect3DExecuteBuffer *buffer = NULL;
	IDirectDraw_QueryInterface(older, &IID_IDirect3D, (void **)&old);
	IDirectDrawSurface7_QueryInterface(target, &IID_IDirectDrawSurface, (void **)&one);
	note("one %x", (int)IDirectDrawSurface_QueryInterface(one, &IID_IDirect3DRGBDevice, (void **)&on));
	if (!on) {
		note("\n");
		return;
	}
	IDirect3D_CreateViewport(old, &view, NULL);
	note(" view %x", (int)IDirect3DDevice_AddViewport(on, view));
	D3DVIEWPORT about = {sizeof about, 0, 0, SIDE, SIDE, SIDE / 2, SIDE / 2, 1, 1, 0, 1};
	note(" set %x\n", (int)IDirect3DViewport_SetViewport(view, &about));
	D3DMATERIAL colors = {.dwSize = sizeof colors, .diffuse = {{0}, {1}, {0}, {1}}, .ambient = {{0}, {1}, {0}, {1}}};
	D3DMATERIALHANDLE name = 0;
	IDirect3D_CreateMaterial(old, &material, NULL);
	IDirect3DMaterial_SetMaterial(material, &colors);
	IDirect3DMaterial_GetHandle(material, on, &name);
	D3DMATRIXHANDLE identity = 0, moved = 0;
	D3DMATRIX matrix = {._11 = 1, ._22 = 1, ._33 = 1, ._44 = 1}, seen = {0};
	note("matrix %x", (int)IDirect3DDevice_CreateMatrix(on, &identity));
	note(" set %x", (int)IDirect3DDevice_SetMatrix(on, identity, &matrix));
	matrix._41 = 1;
	IDirect3DDevice_CreateMatrix(on, &moved);
	IDirect3DDevice_SetMatrix(on, moved, &matrix);
	note(" get %x", (int)IDirect3DDevice_GetMatrix(on, moved, &seen));
	note(" %d\n", thousand(seen._41));
	IDirect3DDevice2 *two = NULL;
	IDirect3D2 *space_two = NULL;
	IDirect3D_QueryInterface(old, &IID_IDirect3D2, (void **)&space_two);
	note("two %x", (int)IDirect3D2_CreateDevice(space_two, &IID_IDirect3DRGBDevice, one, &two));
	for (int state = 0; two && state < 55; ++state) {
		DWORD value = 0xabcdef;
		const HRESULT status = IDirect3DDevice2_GetRenderState(two, state, &value);
		note(" %d %x %x", state, (int)status, (int)value);
	}
	left(two);
	left(space_two);
	note("\n");
	D3DEXECUTEBUFFERDESC size = {.dwSize = sizeof size, .dwFlags = D3DDEB_BUFSIZE, .dwBufferSize = 1024};
	note("buffer %x", (int)IDirect3DDevice_CreateExecuteBuffer(on, &size, &buffer, NULL));
	size = (D3DEXECUTEBUFFERDESC){.dwSize = sizeof size};
	note(" lock %x", (int)IDirect3DExecuteBuffer_Lock(buffer, &size));
	note(" flags %x size %d", (int)size.dwFlags, (int)size.dwBufferSize);
	D3DEXECUTEBUFFERDESC second = {.dwSize = sizeof second};
	note(" again %x\n", (int)IDirect3DExecuteBuffer_Lock(buffer, &second));
	const D3DVERTEX world[] = {{{-1}, {-1}, {0.5f}, {0}, {0}, {-1}, {0}, {0}}, {{-1}, {1}, {0.5f}, {0}, {0}, {-1}, {0}, {1}}, {{1}, {1}, {0.5f}, {0}, {0}, {-1}, {1}, {1}}, {{1}, {-1}, {0.5f}, {0}, {0}, {-1}, {1}, {0}}};
	const D3DTLVERTEX placed[] = {{{4}, {4}, {0.25f}, {1}, {0xffff0000}, {0}, {0}, {0}}, {{20}, {4}, {0.25f}, {1}, {0xffff0000}, {0}, {0}, {0}}, {{4}, {20}, {0.25f}, {1}, {0xffff0000}, {0}, {0}, {0}}};
	BYTE *const bytes = size.lpData;
	memcpy(bytes, world, sizeof world);
	memcpy(bytes + sizeof world, placed, sizeof placed);
	const DWORD start = sizeof world + sizeof placed;
	BYTE *at = bytes + start;
	const D3DSTATE render[] = {{{.drstRenderStateType = D3DRENDERSTATE_CULLMODE}, {{D3DCULL_NONE}}}};
	const D3DSTATE light[] = {{{.dlstLightStateType = D3DLIGHTSTATE_MATERIAL}, {{name}}}, {{.dlstLightStateType = D3DLIGHTSTATE_AMBIENT}, {{0xffffff}}}};
	const D3DSTATE transform[] = {{{.dtstTransformStateType = D3DTRANSFORMSTATE_WORLD}, {{moved}}}, {{.dtstTransformStateType = D3DTRANSFORMSTATE_VIEW}, {{identity}}},
		{{.dtstTransformStateType = D3DTRANSFORMSTATE_PROJECTION}, {{identity}}}};
	const D3DPROCESSVERTICES work[] = {{D3DPROCESSVERTICES_TRANSFORMLIGHT | D3DPROCESSVERTICES_UPDATEEXTENTS, 0, 0, 4, 0}, {D3DPROCESSVERTICES_COPY, 4, 4, 3, 0}};
	const D3DTRIANGLE triangles[] = {{{0}, {1}, {2}, D3DTRIFLAG_EDGEENABLETRIANGLE}, {{0}, {2}, {3}, D3DTRIFLAG_EDGEENABLETRIANGLE}, {{4}, {5}, {6}, D3DTRIFLAG_EDGEENABLETRIANGLE}};
	const D3DSTATUS status = {D3DSETSTATUS_ALL, D3DSTATUS_DEFAULT, {{2048}, {2048}, {0}, {0}}};
	at = instruction(at, D3DOP_SETSTATUS, sizeof status, 1, &status);
	at = instruction(at, D3DOP_STATERENDER, sizeof *render, ARRAYSIZE(render), render);
	at = instruction(at, D3DOP_STATELIGHT, sizeof *light, ARRAYSIZE(light), light);
	at = instruction(at, D3DOP_STATETRANSFORM, sizeof *transform, ARRAYSIZE(transform), transform);
	at = instruction(at, D3DOP_PROCESSVERTICES, sizeof *work, ARRAYSIZE(work), work);
	/* What is drawn lies on a boundary of eight bytes. */
	if ((at - bytes) & 7)
		*(D3DINSTRUCTION *)at = (D3DINSTRUCTION){D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 0}, at += sizeof(D3DINSTRUCTION);
	at = instruction(at, D3DOP_TRIANGLE, sizeof *triangles, ARRAYSIZE(triangles), triangles);
	at = instruction(at, D3DOP_EXIT, 0, 0, NULL);
	D3DEXECUTEDATA data = {.dwSize = sizeof data, .dwVertexCount = 7, .dwInstructionOffset = start, .dwInstructionLength = (DWORD)(at - bytes) - start};
	note("unlock %x", (int)IDirect3DExecuteBuffer_Unlock(buffer));
	note(" again %x", (int)IDirect3DExecuteBuffer_Unlock(buffer));
	note(" data %x\n", (int)IDirect3DExecuteBuffer_SetExecuteData(buffer, &data));
	D3DRECT all = {{0}, {0}, {SIDE}, {SIDE}};
	IDirect3DViewport_Clear(view, 1, &all, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER);
	note("scene %x", (int)IDirect3DDevice_BeginScene(on));
	note(" run %x", (int)IDirect3DDevice_Execute(on, buffer, view, D3DEXECUTE_CLIPPED));
	note(" end %x", (int)IDirect3DDevice_EndScene(on));
	look("placed", 8, 8);
	look("left", 24, 32);
	look("right", 48, 32);
	note("\n");
	data.dwSize = sizeof data;
	note("after %x", (int)IDirect3DExecuteBuffer_GetExecuteData(buffer, &data));
	note(" status %x %x extent %d %d %d %d\n", (int)data.dsStatus.dwFlags, (int)data.dsStatus.dwStatus, (int)data.dsStatus.drExtent.x1, (int)data.dsStatus.drExtent.y1, (int)data.dsStatus.drExtent.x2,
		(int)data.dsStatus.drExtent.y2);
	/* A texture by its number. */
	IDirectDrawSurface7 *const seven = surface(DDSCAPS_TEXTURE, 16, 16, 0, 16, 0xf800, 0x7e0, 0x1f, 0), *const other = surface(DDSCAPS_TEXTURE, 16, 16, 0, 16, 0xf800, 0x7e0, 0x1f, 0);
	IDirect3DTexture *texture = NULL, *loaded = NULL;
	D3DTEXTUREHANDLE number = 0;
	paint(seven, 0xffe0);
	paint(other, 0);
	note("texture %x", (int)IDirectDrawSurface7_QueryInterface(seven, &IID_IDirect3DTexture, (void **)&texture));
	note(" from four %x", (int)IDirectDrawSurface7_QueryInterface(other, &IID_IDirect3DTexture, (void **)&loaded));
	if (texture && loaded) {
		note(" name %x", (int)IDirect3DTexture_GetHandle(texture, on, &number));
		note(" %d load %x", number != 0, (int)IDirect3DTexture_Load(loaded, texture));
		DDSURFACEDESC2 seen_pixels = {.dwSize = sizeof seen_pixels};
		IDirectDrawSurface7_Lock(other, NULL, &seen_pixels, DDLOCK_WAIT, NULL);
		note(" %x", *(WORD *)seen_pixels.lpSurface);
		IDirectDrawSurface7_Unlock(other, NULL);
	}
	left(texture);
	left(loaded);
	left(seven);
	left(other);
	note("\n");
	note("left buffer %d", left(buffer));
	note(" delete %x", (int)IDirect3DDevice_DeleteMatrix(on, moved));
	note(" again %x", (int)IDirect3DDevice_DeleteMatrix(on, moved));
	IDirect3DDevice_DeleteViewport(on, view);
	note(" view %d", left(view));
	note(" material %d", left(material));
	note(" device %d\n", left(on));
	left(one);
	left(old);
}

static DWORD WINAPI run_part(void *part)
{
	((void (*)(void))part)();
	return 0;
}

#ifdef SHOW_LINES
static LONG WINAPI crashed(EXCEPTION_POINTERS *about)
{
	note(" CRASH %x\n", (int)about->ExceptionRecord->ExceptionCode);
	ExitThread(1);
}
#endif

static void run(void (*const *parts)(void), int count)
{
	for (int part = 0; part < count; ++part) {
#ifdef SHOW_LINES
		/* A call the library does not survive ends its part alone. */
		const HANDLE thread = CreateThread(NULL, 0, run_part, (void *)parts[part], 0, NULL);
		if (WaitForSingleObject(thread, 20000) != WAIT_OBJECT_0)
			note("part %d hangs\n", part);
#else
		run_part((void *)parts[part]);
#endif
	}
}

int raven_entry(void)
{
	static void (*const parts[])(void) = {objects, states, blocks, drawing, textures, buffers}, (*const old_parts[])(void) = {old_objects, third, first};
#ifdef SHOW_LINES
	SetUnhandledExceptionFilter(crashed);
#else
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	window = CreateWindowExA(0, "STATIC", "direct3d", WS_POPUP, 20, 20, 64, 48, NULL, NULL, NULL, NULL);
	note("draw %x", (int)DirectDrawCreateEx(NULL, (void **)&draw, &IID_IDirectDraw7, NULL));
	note(" level %x", (int)IDirectDraw7_SetCooperativeLevel(draw, window, DDSCL_NORMAL));
	note(" space %x", (int)IDirectDraw7_QueryInterface(draw, &IID_IDirect3D7, (void **)&space));
	target = surface(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE, SIDE, SIDE, 0, 32, 0xff0000, 0xff00, 0xff, 0);
	depth = surface(DDSCAPS_ZBUFFER, SIDE, SIDE, 0, 16, 0, 0xffff, 0, 0);
	note(" depth %x", (int)IDirectDrawSurface7_AddAttachedSurface(target, depth));
	note(" device %x\n", (int)IDirect3D7_CreateDevice(space, &IID_IDirect3DRGBDevice, target, &device));
	if (device)
		run(parts, ARRAYSIZE(parts));
	note("left device %d", left(device));
	note(" depth %d", left(depth));
	note(" target %d", left(target));
	note(" space %d", left(space));
	note(" draw %d\n", left(draw));
	if (make_older())
		run(old_parts, ARRAYSIZE(old_parts));
	drop_older();
	measured_end();
	return 0;
}
