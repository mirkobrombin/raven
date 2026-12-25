/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The graphics card, through Direct3D 9. */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include "card.h"

void *grab(SIZE_T size);
void release(void *block);

struct card {
	IDirect3D9 *root;
	IDirect3DDevice9 *device;
	HWND window;
	int width, height;
	IDirect3DStateBlock9 *plain;
	/* The picture in the window, as large as its client area. */
	IDirect3DSwapChain9 *chain;
	IDirect3DSurface9 *screen;
	image *target, *depth;
	BOOL drawing;
};

struct image {
	card *owner;
	image_kind kind;
	texels made_of;
	D3DFORMAT format;
	int width, height, levels;
	/* A target or a buffer of depths is drawn on through its surface, and read and filled through the one in memory. */
	IDirect3DSurface9 *surface, *readable;
	IDirect3DBaseTexture9 *texture;
};

/* ---- the device ---- */

static void describe_screen(card *self, D3DPRESENT_PARAMETERS *out)
{
	*out = (D3DPRESENT_PARAMETERS){.BackBufferWidth = self->width, .BackBufferHeight = self->height, .BackBufferFormat = D3DFMT_X8R8G8B8, .BackBufferCount = 1, .SwapEffect = D3DSWAPEFFECT_COPY,
		.hDeviceWindow = self->window, .Windowed = TRUE, .PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE};
}

card *card_open(HWND window)
{
	const HMODULE library = LoadLibraryW(L"d3d9.dll");
	IDirect3D9 *(WINAPI *const create)(UINT) = library ? (void *)GetProcAddress(library, "Direct3DCreate9") : NULL;
	card *const made = create ? grab(sizeof *made) : NULL;
	D3DPRESENT_PARAMETERS screen;
	if (!made)
		return NULL;
	made->window = window ? window : GetDesktopWindow();
	made->width = made->height = 1;
	describe_screen(made, &screen);
	if (!(made->root = create(D3D_SDK_VERSION)) ||
		FAILED(IDirect3D9_CreateDevice(made->root, 0, D3DDEVTYPE_HAL, made->window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE | D3DCREATE_MULTITHREADED | D3DCREATE_NOWINDOWCHANGES, &screen, &made->device))) {
		card_close(made);
		return NULL;
	}
	IDirect3DDevice9_CreateStateBlock(made->device, D3DSBT_ALL, &made->plain);
	return made;
}

void card_close(card *self)
{
	if (!self)
		return;
	if (self->drawing)
		IDirect3DDevice9_EndScene(self->device);
	if (self->plain)
		IDirect3DStateBlock9_Release(self->plain);
	if (self->screen)
		IDirect3DSurface9_Release(self->screen);
	if (self->chain)
		IDirect3DSwapChain9_Release(self->chain);
	if (self->device)
		IDirect3DDevice9_Release(self->device);
	if (self->root)
		IDirect3D9_Release(self->root);
	release(self);
}

void card_ask(card *self, card_abilities *out)
{
	D3DCAPS9 caps = {0};
	IDirect3DDevice9_GetDeviceCaps(self->device, &caps);
	*out = (card_abilities){.misc = caps.PrimitiveMiscCaps, .raster = caps.RasterCaps, .z_compare = caps.ZCmpCaps, .source_blend = caps.SrcBlendCaps, .target_blend = caps.DestBlendCaps,
		.alpha_compare = caps.AlphaCmpCaps, .shade = caps.ShadeCaps, .texture = caps.TextureCaps, .filter = caps.TextureFilterCaps, .address = caps.TextureAddressCaps,
		.texture_side = min(caps.MaxTextureWidth, caps.MaxTextureHeight), .repeat = caps.MaxTextureRepeat, .aspect = caps.MaxTextureAspectRatio, .anisotropy = caps.MaxAnisotropy, .stencil = caps.StencilCaps,
		.vertex = caps.FVFCaps, .operations = caps.TextureOpCaps, .stages = caps.MaxTextureBlendStages, .textures = caps.MaxSimultaneousTextures, .lights = caps.MaxActiveLights,
		.planes = caps.MaxUserClipPlanes, .matrices = caps.MaxVertexBlendMatrices, .processing = caps.VertexProcessingCaps, .w = caps.MaxVertexW};
}

static void begin(card *self)
{
	if (!self->drawing)
		self->drawing = SUCCEEDED(IDirect3DDevice9_BeginScene(self->device));
}
static void end(card *self)
{
	if (self->drawing)
		IDirect3DDevice9_EndScene(self->device);
	self->drawing = FALSE;
}

/* ---- images ---- */

static IDirect3DSurface9 *level_of(IDirect3DBaseTexture9 *from, BOOL cube, int side, int level)
{
	IDirect3DSurface9 *found = NULL;
	if (cube)
		IDirect3DCubeTexture9_GetCubeMapSurface((IDirect3DCubeTexture9 *)from, side, level, &found);
	else
		IDirect3DTexture9_GetSurfaceLevel((IDirect3DTexture9 *)from, level, &found);
	return found;
}
static BOOL is_cube(const image *of) { return IDirect3DBaseTexture9_GetType(of->texture) == D3DRTYPE_CUBETEXTURE; }

static D3DFORMAT depth_format(card *self, BOOL stencil)
{
	static const D3DFORMAT with[] = {D3DFMT_D24S8, D3DFMT_D24FS8}, without[] = {D3DFMT_D24X8, D3DFMT_D24S8, D3DFMT_D16};
	const D3DFORMAT *const tried = stencil ? with : without;
	for (int at = 0; at < (stencil ? 2 : 3); ++at)
		if (SUCCEEDED(IDirect3D9_CheckDeviceFormat(self->root, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, tried[at])))
			return tried[at];
	return D3DFMT_D16;
}

image *image_make(card *self, image_kind kind, texels made_of, int width, int height, int levels, BOOL cube)
{
	static const D3DFORMAT formats[] = {D3DFMT_A8R8G8B8, D3DFMT_DXT1, D3DFMT_DXT2, D3DFMT_DXT3, D3DFMT_DXT4, D3DFMT_DXT5, D3DFMT_V8U8};
	image *const made = grab(sizeof *made);
	HRESULT status;
	if (!made)
		return NULL;
	*made = (image){.owner = self, .kind = kind, .made_of = made_of, .format = formats[made_of], .width = width, .height = height, .levels = levels};
	switch (kind) {
	case IMAGE_TARGET:
		status = IDirect3DDevice9_CreateTexture(self->device, width, height, 1, D3DUSAGE_RENDERTARGET, made->format, D3DPOOL_DEFAULT, (IDirect3DTexture9 **)&made->texture, NULL);
		if (SUCCEEDED(status))
			made->surface = level_of(made->texture, FALSE, 0, 0);
		break;
	case IMAGE_DEPTH:
	case IMAGE_STENCIL:
		status = IDirect3DDevice9_CreateDepthStencilSurface(self->device, width, height, depth_format(self, kind == IMAGE_STENCIL), D3DMULTISAMPLE_NONE, 0, FALSE, &made->surface, NULL);
		break;
	default:
		status = cube ? IDirect3DDevice9_CreateCubeTexture(self->device, width, levels, 0, made->format, D3DPOOL_MANAGED, (IDirect3DCubeTexture9 **)&made->texture, NULL)
			: IDirect3DDevice9_CreateTexture(self->device, width, height, levels, 0, made->format, D3DPOOL_MANAGED, (IDirect3DTexture9 **)&made->texture, NULL);
	}
	if (SUCCEEDED(status))
		return made;
	image_drop(made);
	return NULL;
}

void image_drop(image *from)
{
	if (!from)
		return;
	card *const owner = from->owner;
	if (owner->target == from || owner->depth == from)
		card_target(owner, owner->target == from ? NULL : owner->target, owner->depth == from ? NULL : owner->depth);
	if (from->surface)
		IDirect3DSurface9_Release(from->surface);
	if (from->readable)
		IDirect3DSurface9_Release(from->readable);
	if (from->texture)
		IDirect3DBaseTexture9_Release(from->texture);
	release(from);
}

static IDirect3DSurface9 *readable(image *of)
{
	if (!of->readable)
		IDirect3DDevice9_CreateOffscreenPlainSurface(of->owner->device, of->width, of->height, of->format, D3DPOOL_SYSTEMMEM, &of->readable, NULL);
	return of->readable;
}

void image_upload(image *to, int side, int level, const void *bits, int pitch, int rows)
{
	IDirect3DSurface9 *const place = to->kind == IMAGE_TARGET ? readable(to) : to->texture ? level_of(to->texture, is_cube(to), side, level) : NULL;
	D3DLOCKED_RECT locked;
	if (!place)
		return;
	if (SUCCEEDED(IDirect3DSurface9_LockRect(place, &locked, NULL, 0))) {
		for (int row = 0; row < rows; ++row)
			memcpy((BYTE *)locked.pBits + row * locked.Pitch, (const BYTE *)bits + row * pitch, min(pitch, locked.Pitch));
		IDirect3DSurface9_UnlockRect(place);
		if (to->kind == IMAGE_TARGET)
			IDirect3DDevice9_UpdateSurface(to->owner->device, place, NULL, to->surface, NULL);
	}
	if (to->kind != IMAGE_TARGET)
		IDirect3DSurface9_Release(place);
}

BOOL image_download(image *from, DWORD *out, int pitch)
{
	D3DLOCKED_RECT locked;
	end(from->owner);
	if (!readable(from) || FAILED(IDirect3DDevice9_GetRenderTargetData(from->owner->device, from->surface, from->readable)) || FAILED(IDirect3DSurface9_LockRect(from->readable, &locked, NULL, D3DLOCK_READONLY)))
		return FALSE;
	for (int row = 0; row < from->height; ++row)
		memcpy((BYTE *)out + row * pitch, (const BYTE *)locked.pBits + row * locked.Pitch, from->width * sizeof *out);
	IDirect3DSurface9_UnlockRect(from->readable);
	return TRUE;
}

BOOL image_fill(image *to, const RECT *part, DWORD color)
{
	return SUCCEEDED(IDirect3DDevice9_ColorFill(to->owner->device, to->surface, part, color));
}

void image_clear(image *depth, const RECT *part, float value)
{
	card *const self = depth->owner;
	image *const target_before = self->target, *const depth_before = self->depth;
	D3DVIEWPORT9 before;
	const D3DVIEWPORT9 all = {0, 0, depth->width, depth->height, 0, 1};
	if (!self->target || self->target->width < depth->width || self->target->height < depth->height)
		return;
	card_target(self, target_before, depth);
	IDirect3DDevice9_GetViewport(self->device, &before);
	IDirect3DDevice9_SetViewport(self->device, &all);
	IDirect3DDevice9_Clear(self->device, 1, (const D3DRECT *)part, D3DCLEAR_ZBUFFER, 0, value, 0);
	IDirect3DDevice9_SetViewport(self->device, &before);
	card_target(self, target_before, depth_before);
}

BOOL image_copy(image *to, const RECT *target, const RECT *clip, image *from, const float source[4], BOOL keyed, BOOL smooth)
{
	card *const self = to->owner;
	IDirect3DDevice9 *const device = self->device;
	const float left = target->left - 0.5f, top = target->top - 0.5f, right = target->right - 0.5f, bottom = target->bottom - 0.5f;
	const struct { float x, y, z, w, u, v; } corners[] = {{left, top, 0, 1, source[0], source[1]}, {right, top, 0, 1, source[2], source[1]}, {left, bottom, 0, 1, source[0], source[3]},
		{right, bottom, 0, 1, source[2], source[3]}};
	IDirect3DStateBlock9 *before = NULL;
	image *const target_before = self->target, *const depth_before = self->depth;
	if (FAILED(IDirect3DDevice9_CreateStateBlock(device, D3DSBT_ALL, &before)))
		return FALSE;
	IDirect3DStateBlock9_Apply(self->plain);
	card_target(self, to, NULL);
	IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, FALSE);
	IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, FALSE);
	IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
	IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHATESTENABLE, keyed);
	IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHAFUNC, D3DCMP_NOTEQUAL);
	IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHAREF, 0);
	IDirect3DDevice9_SetRenderState(device, D3DRS_SCISSORTESTENABLE, TRUE);
	IDirect3DDevice9_SetScissorRect(device, clip);
	IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
	IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_MAGFILTER, smooth ? D3DTEXF_LINEAR : D3DTEXF_POINT);
	IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_MINFILTER, smooth ? D3DTEXF_LINEAR : D3DTEXF_POINT);
	IDirect3DDevice9_SetTexture(device, 0, from->texture);
	IDirect3DDevice9_SetFVF(device, D3DFVF_XYZRHW | D3DFVF_TEX1);
	begin(self);
	const HRESULT status = IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, corners, sizeof *corners);
	card_target(self, target_before, depth_before);
	IDirect3DStateBlock9_Apply(before);
	IDirect3DStateBlock9_Release(before);
	return SUCCEEDED(status);
}

/* Shows a part of a target in a place of a window: the screen's own surface is as large as the window. */
BOOL image_show(image *from, HWND window, const RECT *part, const RECT *place)
{
	card *const self = from->owner;
	IDirect3DDevice9 *const device = self->device;
	RECT area;
	if (!GetClientRect(window, &area) || !area.right || !area.bottom)
		return FALSE;
	end(self);
	if (self->window != window || self->width != area.right || self->height != area.bottom || !self->screen) {
		IDirect3DSwapChain9 *chain = NULL;
		D3DPRESENT_PARAMETERS about;
		if (self->screen)
			IDirect3DSurface9_Release(self->screen);
		if (self->chain)
			IDirect3DSwapChain9_Release(self->chain);
		self->screen = NULL;
		self->chain = NULL;
		self->window = window;
		self->width = area.right;
		self->height = area.bottom;
		describe_screen(self, &about);
		if (FAILED(IDirect3DDevice9_CreateAdditionalSwapChain(device, &about, &chain)))
			return FALSE;
		self->chain = chain;
		if (FAILED(IDirect3DSwapChain9_GetBackBuffer(chain, 0, D3DBACKBUFFER_TYPE_MONO, &self->screen)))
			return FALSE;
	}
	return SUCCEEDED(IDirect3DDevice9_StretchRect(device, from->surface, part, self->screen, place, D3DTEXF_NONE)) && SUCCEEDED(IDirect3DSwapChain9_Present(self->chain, place, place, window, NULL, 0));
}

/* ---- drawing ---- */

void card_target(card *self, image *target, image *depth)
{
	D3DVIEWPORT9 view;
	if (self->target == target && self->depth == depth)
		return;
	IDirect3DDevice9_GetViewport(self->device, &view);
	self->target = target;
	self->depth = depth;
	/* Another target takes the depth away when it is larger, and the whole of it as the viewport. */
	IDirect3DDevice9_SetDepthStencilSurface(self->device, NULL);
	if (target)
		IDirect3DDevice9_SetRenderTarget(self->device, 0, target->surface);
	if (depth)
		IDirect3DDevice9_SetDepthStencilSurface(self->device, depth->surface);
	IDirect3DDevice9_SetViewport(self->device, &view);
}

void card_state(card *self, DWORD state, DWORD value) { IDirect3DDevice9_SetRenderState(self->device, state, value); }
void card_stage(card *self, DWORD stage, DWORD state, DWORD value) { IDirect3DDevice9_SetTextureStageState(self->device, stage, state, value); }
void card_sampler(card *self, DWORD stage, DWORD state, DWORD value) { IDirect3DDevice9_SetSamplerState(self->device, stage, state, value); }
void card_texture(card *self, DWORD stage, image *texture) { IDirect3DDevice9_SetTexture(self->device, stage, texture ? texture->texture : NULL); }
void card_transform(card *self, DWORD state, const float *matrix) { IDirect3DDevice9_SetTransform(self->device, state, (const D3DMATRIX *)matrix); }
void card_viewport(card *self, int left, int top, int width, int height, float near_z, float far_z)
{
	const D3DVIEWPORT9 view = {left, top, width, height, near_z, far_z};
	IDirect3DDevice9_SetViewport(self->device, &view);
}
void card_plane(card *self, DWORD index, const float *plane) { IDirect3DDevice9_SetClipPlane(self->device, index, plane); }
void card_light(card *self, DWORD index, const void *light) { IDirect3DDevice9_SetLight(self->device, index, light); }
void card_light_on(card *self, DWORD index, BOOL on) { IDirect3DDevice9_LightEnable(self->device, index, on); }
void card_material(card *self, const void *material) { IDirect3DDevice9_SetMaterial(self->device, material); }
void card_clear(card *self, DWORD count, const RECT *parts, DWORD flags, DWORD color, float z, DWORD stencil)
{
	if (!self->depth)
		flags &= ~(DWORD)(D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
	else if (self->depth->kind != IMAGE_STENCIL)
		flags &= ~(DWORD)D3DCLEAR_STENCIL;
	if (flags)
		IDirect3DDevice9_Clear(self->device, count, (const D3DRECT *)parts, flags, color, z, stencil);
}

HRESULT card_draw(card *self, DWORD kind, DWORD format, const void *vertices, DWORD stride, DWORD vertex_count, const WORD *indices, DWORD index_count)
{
	const DWORD count = indices ? index_count : vertex_count;
	const DWORD pieces = kind == D3DPT_POINTLIST ? count : kind == D3DPT_LINELIST ? count / 2 : kind == D3DPT_LINESTRIP ? (count ? count - 1 : 0) : kind == D3DPT_TRIANGLELIST ? count / 3 : count > 2 ? count - 2 : 0;
	if (!pieces)
		return S_OK;
	begin(self);
	IDirect3DDevice9_SetFVF(self->device, format);
	return indices ? IDirect3DDevice9_DrawIndexedPrimitiveUP(self->device, kind, 0, vertex_count, pieces, indices, D3DFMT_INDEX16, vertices, stride)
		: IDirect3DDevice9_DrawPrimitiveUP(self->device, kind, pieces, vertices, stride);
}
