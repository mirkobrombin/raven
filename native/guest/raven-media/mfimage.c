/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: how the lines of an image lie in memory, and the media buffers that hold images: in memory, in a
 * Direct3D 11 texture, in a Direct3D 9 surface, and a part of another buffer. */
#include "mfplat.h"
#include <d3d11.h>
#include <d3d9.h>
#include <evr.h>
#include <mmsystem.h>

/* Layouts ---------------------------------------------------------------------------------------------------- */

typedef struct {
	DWORD code; /* a four-character code or a D3DFORMAT, as the first field of a video subtype */
	DXGI_FORMAT dxgi;
	BYTE bytes; /* per pixel of the first plane */
	BOOL rgb;
	BOOL half; /* chroma planes with half the lines follow */
	BOOL planar; /* which are two, each with half the pitch */
} image_format;

static const image_format formats[] = {
	{22, DXGI_FORMAT_B8G8R8X8_UNORM, 4, TRUE}, {21, DXGI_FORMAT_B8G8R8A8_UNORM, 4, TRUE}, {32, DXGI_FORMAT_R8G8B8A8_UNORM, 4, TRUE},
	{31, DXGI_FORMAT_R10G10B10A2_UNORM, 4, TRUE}, {113, DXGI_FORMAT_R16G16B16A16_FLOAT, 8, TRUE}, {20, DXGI_FORMAT_UNKNOWN, 3, TRUE},
	{23, DXGI_FORMAT_B5G6R5_UNORM, 2, TRUE}, {24, DXGI_FORMAT_B5G5R5A1_UNORM, 2, TRUE}, {41, DXGI_FORMAT_P8, 1, TRUE}, {50, DXGI_FORMAT_R8_UNORM, 1, TRUE},
	{MAKEFOURCC('N', 'V', '1', '2'), DXGI_FORMAT_NV12, 1, FALSE, TRUE}, {MAKEFOURCC('P', '0', '1', '0'), DXGI_FORMAT_P010, 2, FALSE, TRUE},
	{MAKEFOURCC('P', '0', '1', '6'), DXGI_FORMAT_P016, 2, FALSE, TRUE}, {MAKEFOURCC('Y', 'U', 'Y', '2'), DXGI_FORMAT_YUY2, 2},
	{MAKEFOURCC('U', 'Y', 'V', 'Y'), DXGI_FORMAT_UNKNOWN, 2}, {MAKEFOURCC('A', 'Y', 'U', 'V'), DXGI_FORMAT_AYUV, 4},
	{MAKEFOURCC('Y', 'V', '1', '2'), DXGI_FORMAT_UNKNOWN, 1, FALSE, TRUE, TRUE}, {MAKEFOURCC('I', '4', '2', '0'), DXGI_FORMAT_UNKNOWN, 1, FALSE, TRUE, TRUE},
	{MAKEFOURCC('I', 'Y', 'U', 'V'), DXGI_FORMAT_UNKNOWN, 1, FALSE, TRUE, TRUE}
};

static const image_format *format_of(DWORD code)
{
	for (size_t index = 0; index < ARRAYSIZE(formats); ++index)
		if (formats[index].code == code)
			return &formats[index];
	return NULL;
}

/* The lines of an uncompressed RGB image start at multiples of four bytes. */
static UINT64 stride_of(const image_format *format, DWORD width)
{
	const UINT64 bytes = (UINT64)width * format->bytes;
	return format->rgb ? (bytes + 3) & ~(UINT64)3 : format->bytes == 2 && !format->half ? (bytes + 3) & ~(UINT64)3 : bytes;
}

static UINT64 size_of(const image_format *format, UINT64 stride, DWORD height)
{
	return stride * height + (format->half ? stride * ((height + 1) / 2) : 0);
}

__declspec(dllexport) HRESULT WINAPI MFGetStrideForBitmapInfoHeader(DWORD code, DWORD width, LONG *out)
{
	const image_format *format = format_of(code);
	if (!out)
		return E_POINTER;
	*out = 0;
	if (!format || stride_of(format, width) > MAXLONG)
		return MF_E_INVALIDMEDIATYPE;
	/* Such a header describes RGB images from the bottom up. */
	*out = format->rgb ? -(LONG)stride_of(format, width) : (LONG)stride_of(format, width);
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFGetPlaneSize(DWORD code, DWORD width, DWORD height, DWORD *out)
{
	const image_format *format = format_of(code);
	if (!out)
		return E_POINTER;
	*out = 0;
	if (!format || size_of(format, stride_of(format, width), height) > MAXLONG)
		return MF_E_INVALIDMEDIATYPE;
	*out = (DWORD)size_of(format, stride_of(format, width), height);
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCalculateImageSize(REFGUID subtype, UINT32 width, UINT32 height, UINT32 *out)
{
	GUID base = MFVideoFormat_Base;
	DWORD size;
	if (!out)
		return E_POINTER;
	*out = 0;
	base.Data1 = subtype->Data1;
	if (!guid_equal(&base, subtype) || FAILED(MFGetPlaneSize(subtype->Data1, width, height, &size)))
		return E_INVALIDARG;
	*out = size;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCopyImage(BYTE *to, LONG to_stride, const BYTE *from, LONG from_stride, DWORD width, DWORD lines)
{
	for (; lines; --lines, to += to_stride, from += from_stride)
		memcpy(to, from, width);
	return S_OK;
}

static DWORD magnitude(LONG pitch) { return (DWORD)(pitch < 0 ? -pitch : pitch); }

/* All planes of an image from one pitch to another. */
static void copy_planes(const image_format *format, DWORD width, DWORD height, BYTE *to, LONG to_pitch, const BYTE *from, LONG from_pitch)
{
	const DWORD row = min((DWORD)stride_of(format, width), min(magnitude(to_pitch), magnitude(from_pitch)));
	const DWORD chroma = (height + 1) / 2;
	MFCopyImage(to, to_pitch, from, from_pitch, row, height);
	if (!format->half)
		return;
	to += (ptrdiff_t)to_pitch * height;
	from += (ptrdiff_t)from_pitch * height;
	if (format->planar)
		MFCopyImage(to, to_pitch / 2, from, from_pitch / 2, row / 2, chroma * 2);
	else
		MFCopyImage(to, to_pitch, from, from_pitch, row, chroma);
}

/* Image buffers ---------------------------------------------------------------------------------------------- */

typedef struct {
	IMFMediaBuffer face;
	IMF2DBuffer2 flat;
	IMFDXGIBuffer dxgi;
	IMFGetService services;
	LONG references;
	CRITICAL_SECTION lock;
	const image_format *format;
	DWORD width, height, stride, length; /* without space between the lines */
	DWORD current;
	BOOL bottom_up; /* the last line of the image comes first where the lines have no space between them */
	/* In memory: */
	BYTE *allocation, *pixels;
	/* In a texture, reached through a copy the processor may touch: */
	ID3D11Texture2D *texture, *staging;
	ID3D11DeviceContext *context;
	UINT subresource;
	IMFAttributes *unknowns;
	/* In a surface, reached through a copy where it cannot be locked itself: */
	IDirect3DSurface9 *surface, *surface_copy;
	/* While locked: */
	BYTE *start, *linear;
	LONG pitch;
	unsigned maps, linear_locks, flat_locks;
	BOOL written;
} image_buffer;

static image_buffer *image_of_flat(IMF2DBuffer2 *self) { return CONTAINING_RECORD(self, image_buffer, flat); }
static image_buffer *image_of_dxgi(IMFDXGIBuffer *self) { return CONTAINING_RECORD(self, image_buffer, dxgi); }

static image_buffer *image_of_services(IMFGetService *self) { return CONTAINING_RECORD(self, image_buffer, services); }

static HRESULT WINAPI image_query(IMFMediaBuffer *self, REFIID iid, void **out)
{
	image_buffer *image = (image_buffer *)self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFMediaBuffer))
		*out = self;
	else if (guid_equal(iid, &IID_IMF2DBuffer) || guid_equal(iid, &IID_IMF2DBuffer2))
		*out = &image->flat;
	else if (image->texture && guid_equal(iid, &IID_IMFDXGIBuffer))
		*out = &image->dxgi;
	else if (image->surface && guid_equal(iid, &IID_IMFGetService))
		*out = &image->services;
	else
		return E_NOINTERFACE;
	IMFMediaBuffer_AddRef(self);
	return S_OK;
}

static ULONG WINAPI image_reference(IMFMediaBuffer *self) { return (ULONG)InterlockedIncrement(&((image_buffer *)self)->references); }

static ULONG WINAPI image_release(IMFMediaBuffer *self)
{
	image_buffer *image = (image_buffer *)self;
	const LONG left = InterlockedDecrement(&image->references);
	if (left)
		return (ULONG)left;
	if (image->staging)
		ID3D11Texture2D_Release(image->staging);
	if (image->texture)
		ID3D11Texture2D_Release(image->texture);
	if (image->context)
		ID3D11DeviceContext_Release(image->context);
	if (image->unknowns)
		IMFAttributes_Release(image->unknowns);
	if (image->surface_copy)
		IDirect3DSurface9_Release(image->surface_copy);
	if (image->surface)
		IDirect3DSurface9_Release(image->surface);
	LocalFree(image->allocation);
	LocalFree(image->linear);
	DeleteCriticalSection(&image->lock);
	LocalFree(image);
	return 0;
}

static HRESULT make_staging(image_buffer *image)
{
	D3D11_TEXTURE2D_DESC description;
	ID3D11Device *device;
	HRESULT status;
	ID3D11Texture2D_GetDesc(image->texture, &description);
	description.Width = max(description.Width >> image->subresource % description.MipLevels, 1);
	description.Height = max(description.Height >> image->subresource % description.MipLevels, 1);
	description.MipLevels = description.ArraySize = 1;
	description.SampleDesc.Count = 1;
	description.SampleDesc.Quality = 0;
	description.Usage = D3D11_USAGE_STAGING;
	description.BindFlags = 0;
	description.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
	description.MiscFlags = 0;
	ID3D11Texture2D_GetDevice(image->texture, &device);
	status = ID3D11Device_CreateTexture2D(device, &description, NULL, &image->staging);
	if (SUCCEEDED(status))
		ID3D11Device_GetImmediateContext(device, &image->context);
	ID3D11Device_Release(device);
	return status;
}

/* Render targets that cannot be locked are copied to a surface of the same shape in system memory. */
static HRESULT copy_target(image_buffer *image)
{
	D3DSURFACE_DESC description;
	IDirect3DDevice9 *device;
	HRESULT status = IDirect3DSurface9_GetDevice(image->surface, &device);
	if (FAILED(status))
		return status;
	if (!image->surface_copy && SUCCEEDED(status = IDirect3DSurface9_GetDesc(image->surface, &description)))
		status = IDirect3DDevice9_CreateOffscreenPlainSurface(device, description.Width, description.Height, description.Format, D3DPOOL_SYSTEMMEM,
			&image->surface_copy, NULL);
	if (SUCCEEDED(status))
		status = IDirect3DDevice9_GetRenderTargetData(device, image->surface, image->surface_copy);
	IDirect3DDevice9_Release(device);
	return status;
}

static HRESULT map_surface(image_buffer *image, D3DLOCKED_RECT *out)
{
	HRESULT status = image->surface_copy ? D3DERR_INVALIDCALL : IDirect3DSurface9_LockRect(image->surface, out, NULL, 0);
	if (FAILED(status) && SUCCEEDED(status = copy_target(image)))
		status = IDirect3DSurface9_LockRect(image->surface_copy, out, NULL, 0);
	return status;
}

static void unmap_surface(image_buffer *image)
{
	IDirect3DDevice9 *device;
	if (!image->surface_copy) {
		IDirect3DSurface9_UnlockRect(image->surface);
		return;
	}
	IDirect3DSurface9_UnlockRect(image->surface_copy);
	if (image->written && SUCCEEDED(IDirect3DSurface9_GetDevice(image->surface, &device))) {
		IDirect3DDevice9_UpdateSurface(device, image->surface_copy, NULL, image->surface, NULL);
		IDirect3DDevice9_Release(device);
	}
}

/* With the lock held: makes the first line and the pitch known. */
static HRESULT map_image(image_buffer *image, BOOL write)
{
	D3D11_MAPPED_SUBRESOURCE mapped;
	D3DLOCKED_RECT locked;
	HRESULT status = S_OK;
	if (!image->maps && image->texture) {
		if (!image->staging)
			status = make_staging(image);
		if (SUCCEEDED(status)) {
			ID3D11DeviceContext_CopySubresourceRegion(image->context, (ID3D11Resource *)image->staging, 0, 0, 0, 0, (ID3D11Resource *)image->texture, image->subresource, NULL);
			status = ID3D11DeviceContext_Map(image->context, (ID3D11Resource *)image->staging, 0, D3D11_MAP_READ_WRITE, 0, &mapped);
		}
		if (FAILED(status))
			return status;
		image->start = mapped.pData;
		image->pitch = (LONG)mapped.RowPitch;
		image->written = FALSE;
	} else if (!image->maps && image->surface) {
		if (FAILED(status = map_surface(image, &locked)))
			return status;
		image->start = locked.pBits;
		image->pitch = locked.Pitch;
		image->written = FALSE;
	} else if (!image->maps && image->bottom_up)
		image->start = image->pixels + (ptrdiff_t)-image->pitch * (image->height - 1);
	else if (!image->maps)
		image->start = image->pixels;
	++image->maps;
	image->written |= write;
	return S_OK;
}

static void unmap_image(image_buffer *image)
{
	if (--image->maps)
		return;
	if (image->surface)
		unmap_surface(image);
	if (!image->texture)
		return;
	ID3D11DeviceContext_Unmap(image->context, (ID3D11Resource *)image->staging, 0);
	if (image->written)
		ID3D11DeviceContext_CopySubresourceRegion(image->context, (ID3D11Resource *)image->texture, image->subresource, 0, 0, 0, (ID3D11Resource *)image->staging, 0, NULL);
}

/* Between the image and its bytes without space between the lines, while mapped. */
static void copy_linear(image_buffer *image, BYTE *linear, BOOL out)
{
	const LONG stride = image->bottom_up ? -(LONG)image->stride : (LONG)image->stride;
	BYTE *first = image->bottom_up ? linear + (size_t)image->stride * (image->height - 1) : linear;
	if (out)
		copy_planes(image->format, image->width, image->height, first, stride, image->start, image->pitch);
	else
		copy_planes(image->format, image->width, image->height, image->start, image->pitch, first, stride);
}

static HRESULT WINAPI image_lock(IMFMediaBuffer *self, BYTE **data, DWORD *longest, DWORD *current)
{
	image_buffer *image = (image_buffer *)self;
	HRESULT status = S_OK;
	if (!data)
		return E_POINTER;
	EnterCriticalSection(&image->lock);
	if (image->flat_locks)
		status = MF_E_INVALIDREQUEST;
	else if (!image->linear_locks) {
		if (!(image->linear = LocalAlloc(LMEM_FIXED, image->length)))
			status = E_OUTOFMEMORY;
		else if (SUCCEEDED(status = map_image(image, FALSE))) {
			copy_linear(image, image->linear, TRUE);
			unmap_image(image);
		} else {
			LocalFree(image->linear);
			image->linear = NULL;
		}
	}
	if (SUCCEEDED(status)) {
		++image->linear_locks;
		*data = image->linear;
		if (longest)
			*longest = image->length;
		if (current)
			*current = image->current;
	}
	LeaveCriticalSection(&image->lock);
	return status;
}

static HRESULT WINAPI image_unlock(IMFMediaBuffer *self)
{
	image_buffer *image = (image_buffer *)self;
	HRESULT status = S_OK;
	EnterCriticalSection(&image->lock);
	if (!image->linear_locks)
		status = HRESULT_FROM_WIN32(ERROR_WAS_UNLOCKED);
	else if (!--image->linear_locks) {
		if (SUCCEEDED(status = map_image(image, TRUE))) {
			copy_linear(image, image->linear, FALSE);
			unmap_image(image);
		}
		LocalFree(image->linear);
		image->linear = NULL;
	}
	LeaveCriticalSection(&image->lock);
	return status;
}

static HRESULT WINAPI image_current(IMFMediaBuffer *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ((image_buffer *)self)->current;
	return S_OK;
}

static HRESULT WINAPI image_set_current(IMFMediaBuffer *self, DWORD length)
{
	((image_buffer *)self)->current = length;
	return S_OK;
}

static HRESULT WINAPI image_longest(IMFMediaBuffer *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ((image_buffer *)self)->length;
	return S_OK;
}

static IMFMediaBufferVtbl image_table = {image_query, image_reference, image_release, image_lock, image_unlock, image_current, image_set_current, image_longest};

static HRESULT WINAPI flat_query(IMF2DBuffer2 *self, REFIID iid, void **out) { return image_query(&image_of_flat(self)->face, iid, out); }
static ULONG WINAPI flat_reference(IMF2DBuffer2 *self) { return image_reference(&image_of_flat(self)->face); }
static ULONG WINAPI flat_release(IMF2DBuffer2 *self) { return image_release(&image_of_flat(self)->face); }

static HRESULT WINAPI flat_lock_size(IMF2DBuffer2 *self, MF2DBuffer_LockFlags flags, BYTE **first, LONG *pitch, BYTE **start, DWORD *length)
{
	image_buffer *image = image_of_flat(self);
	HRESULT status;
	if (!first || !pitch || !start || !length)
		return E_POINTER;
	EnterCriticalSection(&image->lock);
	/* The bytes a program holds without space between the lines would be written over these. */
	status = image->linear_locks ? MF_E_UNEXPECTED : map_image(image, (flags & MF2DBuffer_LockFlags_LockTypeMask) != MF2DBuffer_LockFlags_Read);
	if (SUCCEEDED(status)) {
		++image->flat_locks;
		*first = image->start;
		*pitch = image->pitch;
		*start = image->pitch < 0 ? image->start + (ptrdiff_t)image->pitch * (image->height - 1) : image->start;
		*length = (DWORD)size_of(image->format, magnitude(image->pitch), image->height);
	}
	LeaveCriticalSection(&image->lock);
	return status;
}

static HRESULT WINAPI flat_lock(IMF2DBuffer2 *self, BYTE **first, LONG *pitch)
{
	BYTE *start;
	DWORD length;
	return flat_lock_size(self, MF2DBuffer_LockFlags_ReadWrite, first, pitch, &start, &length);
}

static HRESULT WINAPI flat_unlock(IMF2DBuffer2 *self)
{
	image_buffer *image = image_of_flat(self);
	HRESULT status = S_OK;
	EnterCriticalSection(&image->lock);
	if (!image->flat_locks)
		status = HRESULT_FROM_WIN32(ERROR_WAS_UNLOCKED);
	else {
		--image->flat_locks;
		unmap_image(image);
	}
	LeaveCriticalSection(&image->lock);
	return status;
}

static HRESULT WINAPI flat_first_line(IMF2DBuffer2 *self, BYTE **first, LONG *pitch)
{
	image_buffer *image = image_of_flat(self);
	HRESULT status = S_OK;
	if (!first || !pitch)
		return E_POINTER;
	EnterCriticalSection(&image->lock);
	if (!image->flat_locks)
		status = HRESULT_FROM_WIN32(ERROR_WAS_UNLOCKED);
	else {
		*first = image->start;
		*pitch = image->pitch;
	}
	LeaveCriticalSection(&image->lock);
	return status;
}

static HRESULT WINAPI flat_is_contiguous(IMF2DBuffer2 *self, WINBOOL *out)
{
	(void)self;
	if (!out)
		return E_POINTER;
	*out = FALSE;
	return S_OK;
}

static HRESULT WINAPI flat_length(IMF2DBuffer2 *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = image_of_flat(self)->length;
	return S_OK;
}

static HRESULT copy_contiguous(image_buffer *image, BYTE *bytes, DWORD size, BOOL out)
{
	HRESULT status;
	if (!bytes)
		return E_POINTER;
	if (size < image->length)
		return E_INVALIDARG;
	EnterCriticalSection(&image->lock);
	status = image->linear_locks ? MF_E_UNEXPECTED : map_image(image, !out);
	if (SUCCEEDED(status)) {
		copy_linear(image, bytes, out);
		unmap_image(image);
	}
	LeaveCriticalSection(&image->lock);
	return status;
}

static HRESULT WINAPI flat_copy_to(IMF2DBuffer2 *self, BYTE *bytes, DWORD size) { return copy_contiguous(image_of_flat(self), bytes, size, TRUE); }
static HRESULT WINAPI flat_copy_from(IMF2DBuffer2 *self, const BYTE *bytes, DWORD size) { return copy_contiguous(image_of_flat(self), (BYTE *)bytes, size, FALSE); }

static HRESULT WINAPI flat_copy_image(IMF2DBuffer2 *self, IMF2DBuffer2 *to)
{
	image_buffer *image = image_of_flat(self);
	BYTE *bytes;
	HRESULT status;
	if (!to)
		return E_POINTER;
	if (!(bytes = LocalAlloc(LMEM_FIXED, image->length)))
		return E_OUTOFMEMORY;
	status = copy_contiguous(image, bytes, image->length, TRUE);
	if (SUCCEEDED(status))
		status = IMF2DBuffer2_ContiguousCopyFrom(to, bytes, image->length);
	LocalFree(bytes);
	return status;
}

static IMF2DBuffer2Vtbl flat_table = {
	flat_query, flat_reference, flat_release, flat_lock, flat_unlock, flat_first_line, flat_is_contiguous, flat_length, flat_copy_to, flat_copy_from, flat_lock_size, flat_copy_image
};

static HRESULT WINAPI dxgi_query(IMFDXGIBuffer *self, REFIID iid, void **out) { return image_query(&image_of_dxgi(self)->face, iid, out); }
static ULONG WINAPI dxgi_reference(IMFDXGIBuffer *self) { return image_reference(&image_of_dxgi(self)->face); }
static ULONG WINAPI dxgi_release(IMFDXGIBuffer *self) { return image_release(&image_of_dxgi(self)->face); }
static HRESULT WINAPI dxgi_resource(IMFDXGIBuffer *self, REFIID iid, void **out) { return ID3D11Texture2D_QueryInterface(image_of_dxgi(self)->texture, iid, out); }

static HRESULT WINAPI dxgi_subresource(IMFDXGIBuffer *self, UINT *out)
{
	if (!out)
		return E_POINTER;
	*out = image_of_dxgi(self)->subresource;
	return S_OK;
}

static HRESULT WINAPI dxgi_unknown(IMFDXGIBuffer *self, REFIID key, REFIID iid, void **out)
{
	const HRESULT status = IMFAttributes_GetUnknown(image_of_dxgi(self)->unknowns, key, iid, out);
	return status == MF_E_ATTRIBUTENOTFOUND ? MF_E_NOT_FOUND : status;
}

static HRESULT WINAPI dxgi_set_unknown(IMFDXGIBuffer *self, REFIID key, IUnknown *object)
{
	IMFAttributes *unknowns = image_of_dxgi(self)->unknowns;
	if (!object)
		return IMFAttributes_DeleteItem(unknowns, key);
	return SUCCEEDED(IMFAttributes_GetItem(unknowns, key, NULL)) ? HRESULT_FROM_WIN32(ERROR_OBJECT_ALREADY_EXISTS) : IMFAttributes_SetUnknown(unknowns, key, object);
}

static IMFDXGIBufferVtbl dxgi_table = {dxgi_query, dxgi_reference, dxgi_release, dxgi_resource, dxgi_subresource, dxgi_unknown, dxgi_set_unknown};

static HRESULT WINAPI services_query(IMFGetService *self, REFIID iid, void **out) { return image_query(&image_of_services(self)->face, iid, out); }
static ULONG WINAPI services_reference(IMFGetService *self) { return image_reference(&image_of_services(self)->face); }
static ULONG WINAPI services_release(IMFGetService *self) { return image_release(&image_of_services(self)->face); }

static HRESULT WINAPI services_get(IMFGetService *self, REFGUID service, REFIID iid, void **out)
{
	return guid_equal(service, &MR_BUFFER_SERVICE) ? IDirect3DSurface9_QueryInterface(image_of_services(self)->surface, iid, out) : MF_E_UNSUPPORTED_SERVICE;
}

static IMFGetServiceVtbl services_table = {services_query, services_reference, services_release, services_get};

static HRESULT make_image(const image_format *format, DWORD width, DWORD height, BOOL bottom_up, image_buffer **out)
{
	image_buffer *image;
	if (!format || !width || !height || size_of(format, stride_of(format, width) + 64, height) > MAXLONG)
		return MF_E_INVALIDMEDIATYPE;
	if (!(image = LocalAlloc(LPTR, sizeof *image)))
		return E_OUTOFMEMORY;
	image->face.lpVtbl = &image_table;
	image->flat.lpVtbl = &flat_table;
	image->dxgi.lpVtbl = &dxgi_table;
	image->services.lpVtbl = &services_table;
	image->references = 1;
	InitializeCriticalSection(&image->lock);
	image->format = format;
	image->width = width;
	image->height = height;
	image->stride = (DWORD)stride_of(format, width);
	image->length = (DWORD)size_of(format, image->stride, height);
	image->bottom_up = bottom_up && format->rgb;
	*out = image;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreate2DMediaBuffer(DWORD width, DWORD height, DWORD code, WINBOOL bottom_up, IMFMediaBuffer **out)
{
	image_buffer *image;
	HRESULT status;
	DWORD pitch;
	if (!out)
		return E_POINTER;
	*out = NULL;
	status = make_image(format_of(code), width, height, bottom_up, &image);
	if (FAILED(status))
		return status;
	pitch = (image->stride + 63) & ~63u;
	if (!(image->allocation = LocalAlloc(LPTR, (SIZE_T)size_of(image->format, pitch, height) + 63))) {
		image_release(&image->face);
		return E_OUTOFMEMORY;
	}
	image->pixels = (BYTE *)(((uintptr_t)image->allocation + 63) & ~(uintptr_t)63);
	image->pitch = image->bottom_up ? -(LONG)pitch : (LONG)pitch;
	*out = &image->face;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateDXGISurfaceBuffer(REFIID iid, IUnknown *surface, UINT subresource, WINBOOL bottom_up, IMFMediaBuffer **out)
{
	D3D11_TEXTURE2D_DESC description;
	const image_format *format = NULL;
	ID3D11Texture2D *texture;
	image_buffer *image;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!surface || !guid_equal(iid, &IID_ID3D11Texture2D) || FAILED(IUnknown_QueryInterface(surface, &IID_ID3D11Texture2D, (void **)&texture)))
		return E_INVALIDARG;
	ID3D11Texture2D_GetDesc(texture, &description);
	for (size_t index = 0; index < ARRAYSIZE(formats) && !format; ++index)
		if (formats[index].dxgi != DXGI_FORMAT_UNKNOWN && formats[index].dxgi == description.Format)
			format = &formats[index];
	status = subresource < description.MipLevels * description.ArraySize ? make_image(format, max(description.Width >> subresource % description.MipLevels, 1),
		max(description.Height >> subresource % description.MipLevels, 1), bottom_up, &image) : E_INVALIDARG;
	if (FAILED(status)) {
		ID3D11Texture2D_Release(texture);
		return status;
	}
	image->texture = texture;
	image->subresource = subresource;
	status = MFCreateAttributes(&image->unknowns, 0);
	if (FAILED(status))
		image_release(&image->face);
	else
		*out = &image->face;
	return status;
}

__declspec(dllexport) HRESULT WINAPI MFCreateDXSurfaceBuffer(REFIID iid, IUnknown *object, WINBOOL bottom_up, IMFMediaBuffer **out)
{
	D3DSURFACE_DESC description;
	IDirect3DSurface9 *surface;
	image_buffer *image;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!object || !guid_equal(iid, &IID_IDirect3DSurface9) || FAILED(IUnknown_QueryInterface(object, iid, (void **)&surface)))
		return E_INVALIDARG;
	if (FAILED(status = IDirect3DSurface9_GetDesc(surface, &description)) ||
		FAILED(status = make_image(format_of(description.Format), description.Width, description.Height, bottom_up, &image))) {
		IDirect3DSurface9_Release(surface);
		return status;
	}
	image->surface = surface;
	*out = &image->face;
	return S_OK;
}

/* A part of another buffer ----------------------------------------------------------------------------------- */

typedef struct {
	IMFMediaBuffer face;
	LONG references;
	IMFMediaBuffer *whole;
	DWORD offset, length, current;
} buffer_part;

static HRESULT WINAPI part_query(IMFMediaBuffer *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!guid_equal(iid, &IID_IUnknown) && !guid_equal(iid, &IID_IMFMediaBuffer))
		return E_NOINTERFACE;
	*out = self;
	IMFMediaBuffer_AddRef(self);
	return S_OK;
}

static ULONG WINAPI part_reference(IMFMediaBuffer *self) { return (ULONG)InterlockedIncrement(&((buffer_part *)self)->references); }

static ULONG WINAPI part_release(IMFMediaBuffer *self)
{
	buffer_part *part = (buffer_part *)self;
	const LONG left = InterlockedDecrement(&part->references);
	if (left)
		return (ULONG)left;
	IMFMediaBuffer_Release(part->whole);
	LocalFree(part);
	return 0;
}

static HRESULT WINAPI part_lock(IMFMediaBuffer *self, BYTE **data, DWORD *longest, DWORD *current)
{
	buffer_part *part = (buffer_part *)self;
	HRESULT status;
	if (!data)
		return E_POINTER;
	status = IMFMediaBuffer_Lock(part->whole, data, NULL, NULL);
	if (FAILED(status))
		return status;
	*data += part->offset;
	if (longest)
		*longest = part->length;
	if (current)
		*current = part->current;
	return S_OK;
}

static HRESULT WINAPI part_unlock(IMFMediaBuffer *self) { return IMFMediaBuffer_Unlock(((buffer_part *)self)->whole); }

static HRESULT WINAPI part_current(IMFMediaBuffer *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ((buffer_part *)self)->current;
	return S_OK;
}

static HRESULT WINAPI part_set_current(IMFMediaBuffer *self, DWORD length)
{
	buffer_part *part = (buffer_part *)self;
	if (length > part->length)
		return E_INVALIDARG;
	part->current = length;
	return S_OK;
}

static HRESULT WINAPI part_longest(IMFMediaBuffer *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ((buffer_part *)self)->length;
	return S_OK;
}

static IMFMediaBufferVtbl part_table = {part_query, part_reference, part_release, part_lock, part_unlock, part_current, part_set_current, part_longest};

__declspec(dllexport) HRESULT WINAPI MFCreateMediaBufferWrapper(IMFMediaBuffer *whole, DWORD offset, DWORD length, IMFMediaBuffer **out)
{
	buffer_part *part;
	DWORD longest;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!whole)
		return E_INVALIDARG;
	status = IMFMediaBuffer_GetMaxLength(whole, &longest);
	if (FAILED(status))
		return status;
	if (offset > longest || length > longest - offset)
		return E_INVALIDARG;
	if (!(part = LocalAlloc(LPTR, sizeof *part)))
		return E_OUTOFMEMORY;
	part->face.lpVtbl = &part_table;
	part->references = 1;
	part->whole = whole;
	IMFMediaBuffer_AddRef(whole);
	part->offset = offset;
	part->length = length;
	*out = &part->face;
	return S_OK;
}
