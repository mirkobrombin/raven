/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A Direct3D 11 device or surface as an object of the Windows Runtime, which hands the DXGI object it stands for back to those that ask.
 * Capturing the screen and drawing with Win2D take their devices this way. */
#include "partner.h"
#include <dxgi1_3.h>
#include <windows.foundation.h>
#include <windows.graphics.directx.direct3d11.h>

#ifndef RO_E_CLOSED
#define RO_E_CLOSED ((HRESULT)0x80000013)
#endif

typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDevice runtime_device;
typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDeviceVtbl runtime_device_table;
typedef __x_ABI_CWindows_CFoundation_CIClosable closable;
typedef __x_ABI_CWindows_CFoundation_CIClosableVtbl closable_table_type;

static const IID device_face = {0xa37624ab, 0x8d5f, 0x4650, {0x9d, 0x3e, 0x9e, 0xae, 0x3d, 0x9b, 0xc6, 0x70}},
	surface_face = {0x0bf4a146, 0x13c1, 0x4694, {0xbe, 0xe3, 0x7a, 0xbf, 0x15, 0xea, 0xf5, 0x86}},
	closable_face = {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}},
	inspectable_face = {0xaf86e2e0, 0xb12d, 0x4c6a, {0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90}},
	agile_face = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}},
	unknown_face = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
	/* IDirect3DDxgiInterfaceAccess, which the public headers here leave out. */
	access_face = {0xa9b3d012, 0x3df2, 0x4ee3, {0xb8, 0xd1, 0x86, 0x95, 0xf4, 0x57, 0xd3, 0xc1}};

typedef struct access access;
typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(access *, REFIID, void **);
	ULONG (STDMETHODCALLTYPE *AddRef)(access *);
	ULONG (STDMETHODCALLTYPE *Release)(access *);
	HRESULT (STDMETHODCALLTYPE *GetInterface)(access *, REFIID, void **);
} access_table_type;
struct access {
	const access_table_type *table;
};

/* The first face is the device's or the surface's, by what the object stands for. */
typedef struct {
	const void *face;
	closable closing;
	access opening;
	LONG references;
	BOOL surface;
	IUnknown *held;
} runtime_object;

#define FROM(face, member) CONTAINING_RECORD(face, runtime_object, member)

static BOOL same_guid(REFIID left, REFIID right)
{
	const ULONG *const a = (const ULONG *)left, *const b = (const ULONG *)right;
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static HRESULT query(runtime_object *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (same_guid(iid, &unknown_face) || same_guid(iid, &inspectable_face) || same_guid(iid, &agile_face) ||
		same_guid(iid, self->surface ? &surface_face : &device_face))
		*out = self;
	else if (same_guid(iid, &closable_face))
		*out = &self->closing;
	else if (same_guid(iid, &access_face))
		*out = &self->opening;
	else
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG release(runtime_object *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->held)
			IUnknown_Release(self->held);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static HRESULT no_interfaces(ULONG *count, IID **iids)
{
	*count = 0;
	*iids = NULL;
	return S_OK;
}
