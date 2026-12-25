/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The interface of the helper libraries of Direct3D 10 and 11, for which the toolchain has no headers. The two say the same with other
 * names: DIRECT3D is the version meant, and D3DX(Name) a function or type of it. */
#pragma once

#ifndef DIRECT3D
#define DIRECT3D 11
#endif

#if DIRECT3D == 11
#include <d3d11.h>
#define D3DX(name) D3DX11##name
#define D3D(name) D3D11_##name
#define DEVICE_KIND(name) ID3D11##name
#define DEVICE_IID(name) IID_ID3D11##name
#define CONTEXT_FIRST ID3D11DeviceContext *context,
#define CUBE_VIEW D3D11_SRV_DIMENSION_TEXTURECUBE
#else
#include <d3d10_1.h>
#define D3DX(name) D3DX10##name
#define D3D(name) D3D10_##name
#define DEVICE_KIND(name) ID3D10##name
#define DEVICE_IID(name) IID_ID3D10##name
#define CONTEXT_FIRST
#define CUBE_VIEW D3D10_SRV_DIMENSION_TEXTURECUBE
#endif

enum { D3DX_DEFAULT_VALUE = -1 };

/* The numbers of these are the ones Direct3D 9's helper library has, and so are the names. */
#ifndef D3DX_FILTER_NONE
enum {
	D3DX_FROM_FILE = -3,
	D3DX_FILTER_NONE = 1, D3DX_FILTER_POINT, D3DX_FILTER_LINEAR, D3DX_FILTER_TRIANGLE, D3DX_FILTER_BOX,
	D3DX_FILTER_MIRROR_U = 1 << 16, D3DX_FILTER_MIRROR_V = 2 << 16, D3DX_FILTER_MIRROR_W = 4 << 16,
	D3DX_FILTER_DITHER = 1 << 19, D3DX_FILTER_DITHER_DIFFUSION = 2 << 19, D3DX_FILTER_SRGB_IN = 1 << 21, D3DX_FILTER_SRGB_OUT = 2 << 21
};

enum {
	D3DX_NORMALMAP_MIRROR_U = 1 << 16, D3DX_NORMALMAP_MIRROR_V = 2 << 16, D3DX_NORMALMAP_INVERTSIGN = 8 << 16,
	D3DX_NORMALMAP_COMPUTE_OCCLUSION = 16 << 16,
	D3DX_CHANNEL_RED = 1, D3DX_CHANNEL_BLUE = 2, D3DX_CHANNEL_GREEN = 4, D3DX_CHANNEL_ALPHA = 8, D3DX_CHANNEL_LUMINANCE = 16
};
#endif

typedef enum { D3DX_BMP, D3DX_JPG, D3DX_PNG = 3, D3DX_DDS, D3DX_TIFF = 10, D3DX_GIF, D3DX_WMP } image_kind;

typedef struct {
	UINT Width, Height, Depth, ArraySize, MipLevels, MiscFlags;
	DXGI_FORMAT Format;
	D3D(RESOURCE_DIMENSION) ResourceDimension;
	image_kind ImageFileFormat;
} D3DX(_IMAGE_INFO);

typedef struct {
	UINT Width, Height, Depth, FirstMipLevel, MipLevels;
	D3D(USAGE) Usage;
	UINT BindFlags, CpuAccessFlags, MiscFlags;
	DXGI_FORMAT Format;
	UINT Filter, MipFilter;
	D3DX(_IMAGE_INFO) *pSrcInfo;
} D3DX(_IMAGE_LOAD_INFO);

typedef struct {
	D3D(BOX) *pSrcBox, *pDstBox;
	UINT SrcFirstMip, DstFirstMip, NumMips, SrcFirstElement, DstFirstElement, NumElements, Filter, MipFilter;
} D3DX(_TEXTURE_LOAD_INFO);

/* Neither of these two is an object of COM. */
typedef struct data_loader data_loader;
typedef struct {
	HRESULT (WINAPI *Load)(data_loader *self);
	HRESULT (WINAPI *Decompress)(data_loader *self, void **data, SIZE_T *size);
	HRESULT (WINAPI *Destroy)(data_loader *self);
} data_loader_methods;
struct data_loader { const data_loader_methods *lpVtbl; };

typedef struct data_processor data_processor;
typedef struct {
	HRESULT (WINAPI *Process)(data_processor *self, void *data, SIZE_T size);
	HRESULT (WINAPI *CreateDeviceObject)(data_processor *self, void **object);
	HRESULT (WINAPI *Destroy)(data_processor *self);
} data_processor_methods;
struct data_processor { const data_processor_methods *lpVtbl; };
