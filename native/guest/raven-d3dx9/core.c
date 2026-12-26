/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The library's start, buffers, and what it says of itself and of devices. */
#include <initguid.h>
#include "d3dx.h"

void *grow(void *block, size_t size)
{
	return block ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, block, size) : ALLOC(size);
}

typedef struct {
	ID3DXBuffer ID3DXBuffer_iface;
	LONG references;
	DWORD size;
	/* Matrices and vectors read from here are aligned as their programs expect. */
	__attribute__((aligned(16))) BYTE data[];
} buffer;

static void buffer_free(buffer *self)
{
	FREE(self);
}
COUNTED(buffer, buffer, ID3DXBuffer)

static void *WINAPI buffer_pointer(ID3DXBuffer *iface)
{
	return ((buffer *)iface)->data;
}

static DWORD WINAPI buffer_size(ID3DXBuffer *iface)
{
	return ((buffer *)iface)->size;
}

HRESULT WINAPI D3DXCreateBuffer(DWORD size, ID3DXBuffer **out)
{
	static ID3DXBufferVtbl methods = {buffer_query, buffer_add, buffer_release, buffer_pointer, buffer_size};
	if (!out)
		return D3DERR_INVALIDCALL;
	buffer *const self = ALLOC(sizeof *self + size);
	if (!self)
		return E_OUTOFMEMORY;
	self->ID3DXBuffer_iface.lpVtbl = &methods;
	self->references = 1;
	self->size = size;
	*out = &self->ID3DXBuffer_iface;
	return D3D_OK;
}

/* Every version of the library is this one, so it fits the programs of all of them. */
BOOL WINAPI D3DXCheckVersion(UINT direct3d, UINT library)
{
	return direct3d == D3D_SDK_VERSION && library >= 24 && library <= 43;
}

BOOL WINAPI D3DXDebugMute(BOOL mute)
{
	static LONG muted;
	return InterlockedExchange(&muted, mute);
}

/* The functions are the same on every processor, which programs of the library's first versions ask and set. */
DWORD WINAPI D3DXCpuOptimizations(BOOL wanted)
{
	(void)wanted;
	return 0;
}

UINT WINAPI D3DXGetDriverLevel(IDirect3DDevice9 *device)
{
	D3DCAPS9 caps;
	if (!device || FAILED(IDirect3DDevice9_GetDeviceCaps(device, &caps)))
		return 0;
	return caps.PixelShaderVersion >= D3DPS_VERSION(2, 0) ? 900 : caps.PixelShaderVersion ? 800 : 700;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
