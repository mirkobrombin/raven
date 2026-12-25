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

static HRESULT class_name(const runtime_object *self, HSTRING *name)
{
	static const WCHAR device[] = L"Windows.Graphics.DirectX.Direct3D11.IDirect3DDevice", surface[] = L"Windows.Graphics.DirectX.Direct3D11.IDirect3DSurface";
	HRESULT (WINAPI *const create)(const WCHAR *, UINT32, HSTRING *) = (void *)GetProcAddress(LoadLibraryW(L"combase.dll"), "WindowsCreateString");
	return create ? self->surface ? create(surface, ARRAYSIZE(surface) - 1, name) : create(device, ARRAYSIZE(device) - 1, name) : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE main_query(runtime_device *face, REFIID iid, void **out) { return query((runtime_object *)face, iid, out); }
static ULONG STDMETHODCALLTYPE main_reference(runtime_device *face) { return InterlockedIncrement(&((runtime_object *)face)->references); }
static ULONG STDMETHODCALLTYPE main_release(runtime_device *face) { return release((runtime_object *)face); }
static HRESULT STDMETHODCALLTYPE main_interfaces(runtime_device *face, ULONG *count, IID **iids) { return no_interfaces(count, iids); }
static HRESULT STDMETHODCALLTYPE main_class(runtime_device *face, HSTRING *name) { return class_name((runtime_object *)face, name); }

static HRESULT STDMETHODCALLTYPE main_trust(runtime_device *face, TrustLevel *level)
{
	*level = BaseTrust;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE device_trim(runtime_device *face)
{
	/* IDXGIDevice3, whose Trim lets go of memory the driver keeps for later. */
	static const IID third = {0x6007896c, 0x3244, 0x4afd, {0xbf, 0x18, 0xa6, 0xd3, 0xbe, 0xda, 0x50, 0x23}};
	IUnknown *const held = ((runtime_object *)face)->held;
	IDXGIDevice3 *device;
	if (!held)
		return RO_E_CLOSED;
	if (SUCCEEDED(IUnknown_QueryInterface(held, &third, (void **)&device))) {
		IDXGIDevice3_Trim(device);
		IDXGIDevice3_Release(device);
	}
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE surface_description(runtime_device *face, struct __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CDirect3DSurfaceDescription *out)
{
	IDXGISurface *const surface = (IDXGISurface *)((runtime_object *)face)->held;
	DXGI_SURFACE_DESC about;
	if (!out)
		return E_POINTER;
	if (!surface)
		return RO_E_CLOSED;
	const HRESULT status = IDXGISurface_GetDesc(surface, &about);
	if (FAILED(status))
		return status;
	out->Width = (INT32)about.Width;
	out->Height = (INT32)about.Height;
	/* The two enumerations have the same numbers. */
	*(INT32 *)&out->Format = (INT32)about.Format;
	out->MultisampleDescription.Count = (INT32)about.SampleDesc.Count;
	out->MultisampleDescription.Quality = (INT32)about.SampleDesc.Quality;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE closing_query(closable *face, REFIID iid, void **out) { return query(FROM(face, closing), iid, out); }
static ULONG STDMETHODCALLTYPE closing_reference(closable *face) { return InterlockedIncrement(&FROM(face, closing)->references); }
static ULONG STDMETHODCALLTYPE closing_release(closable *face) { return release(FROM(face, closing)); }
static HRESULT STDMETHODCALLTYPE closing_interfaces(closable *face, ULONG *count, IID **iids) { return no_interfaces(count, iids); }
static HRESULT STDMETHODCALLTYPE closing_class(closable *face, HSTRING *name) { return class_name(FROM(face, closing), name); }

static HRESULT STDMETHODCALLTYPE closing_trust(closable *face, TrustLevel *level)
{
	*level = BaseTrust;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE closing_close(closable *face)
{
	IUnknown *const held = InterlockedExchangePointer((void **)&FROM(face, closing)->held, NULL);
	if (held)
		IUnknown_Release(held);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE access_query(access *face, REFIID iid, void **out) { return query(FROM(face, opening), iid, out); }
static ULONG STDMETHODCALLTYPE access_reference(access *face) { return InterlockedIncrement(&FROM(face, opening)->references); }
static ULONG STDMETHODCALLTYPE access_release(access *face) { return release(FROM(face, opening)); }

static HRESULT STDMETHODCALLTYPE access_interface(access *face, REFIID iid, void **out)
{
	IUnknown *const held = FROM(face, opening)->held;
	if (!out)
		return E_POINTER;
	*out = NULL;
	return held ? IUnknown_QueryInterface(held, iid, out) : RO_E_CLOSED;
}

static const runtime_device_table device_table = {main_query, main_reference, main_release, main_interfaces, main_class, main_trust, device_trim};
/* The methods of the surface take it under the type of its first face, as they are the same but for the last. */
static const struct {
	void *methods[7];
} surface_table = {{(void *)main_query, (void *)main_reference, (void *)main_release, (void *)main_interfaces, (void *)main_class, (void *)main_trust,
	(void *)surface_description}};
static closable_table_type closing_table = {closing_query, closing_reference, closing_release, closing_interfaces, closing_class, closing_trust, closing_close};
static const access_table_type access_table = {access_query, access_reference, access_release, access_interface};

static HRESULT wrap(IUnknown *given, REFIID kind, BOOL surface, void **out)
{
	IUnknown *held;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!given)
		return E_INVALIDARG;
	const HRESULT status = IUnknown_QueryInterface(given, kind, (void **)&held);
	if (FAILED(status))
		return status;
	runtime_object *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	if (!self) {
		IUnknown_Release(held);
		return E_OUTOFMEMORY;
	}
	self->face = surface ? (const void *)&surface_table : &device_table;
	self->closing.lpVtbl = &closing_table;
	self->opening.table = &access_table;
	self->references = 1;
	self->surface = surface;
	self->held = held;
	*out = self;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI CreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice *device, IInspectable **out)
{
	static const IID dxgi_device = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
	return wrap((IUnknown *)device, &dxgi_device, FALSE, (void **)out);
}

__declspec(dllexport) HRESULT WINAPI CreateDirect3D11SurfaceFromDXGISurface(IDXGISurface *surface, IInspectable **out)
{
	static const IID dxgi_surface = {0xcafcb56c, 0x6ac3, 0x4889, {0xbf, 0x47, 0x9e, 0x23, 0xbb, 0xd2, 0x60, 0xec}};
	return wrap((IUnknown *)surface, &dxgi_surface, TRUE, (void **)out);
}
