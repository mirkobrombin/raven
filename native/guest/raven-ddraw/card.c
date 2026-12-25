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
