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
