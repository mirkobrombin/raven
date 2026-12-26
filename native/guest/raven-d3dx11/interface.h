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

typedef struct thread_pump thread_pump;
typedef struct {
	HRESULT (WINAPI *QueryInterface)(thread_pump *self, REFIID iid, void **out);
	ULONG (WINAPI *AddRef)(thread_pump *self);
	ULONG (WINAPI *Release)(thread_pump *self);
	HRESULT (WINAPI *AddWorkItem)(thread_pump *self, data_loader *loader, data_processor *processor, HRESULT *result, void **object);
	UINT (WINAPI *GetWorkItemCount)(thread_pump *self);
	HRESULT (WINAPI *WaitForAllItems)(thread_pump *self);
	HRESULT (WINAPI *ProcessDeviceWorkItems)(thread_pump *self, UINT count);
	HRESULT (WINAPI *PurgeAllItems)(thread_pump *self);
	HRESULT (WINAPI *GetQueueStatus)(thread_pump *self, UINT *loading, UINT *processing, UINT *waiting);
} thread_pump_methods;
struct thread_pump { const thread_pump_methods *lpVtbl; };

typedef D3DX(_IMAGE_INFO) image_info;
typedef D3DX(_IMAGE_LOAD_INFO) image_load_info;
typedef D3DX(_TEXTURE_LOAD_INFO) texture_load_info;
typedef DEVICE_KIND(Device) device_type;
typedef DEVICE_KIND(Resource) resource_type;
typedef DEVICE_KIND(ShaderResourceView) view_type;
typedef D3D_SHADER_MACRO shader_macro;

HRESULT WINAPI D3DX(CheckVersion)(UINT sdk, UINT helper);
HRESULT WINAPI D3DX(GetImageInfoFromMemory)(const void *data, SIZE_T size, thread_pump *pump, image_info *info, HRESULT *result);
HRESULT WINAPI D3DX(CreateTextureFromMemory)(device_type *device, const void *data, SIZE_T size, image_load_info *load, thread_pump *pump,
	resource_type **texture, HRESULT *result);
HRESULT WINAPI D3DX(CreateShaderResourceViewFromMemory)(device_type *device, const void *data, SIZE_T size, image_load_info *load, thread_pump *pump,
	view_type **view, HRESULT *result);
HRESULT WINAPI D3DX(LoadTextureFromTexture)(CONTEXT_FIRST resource_type *from, texture_load_info *load, resource_type *to);
HRESULT WINAPI D3DX(FilterTexture)(CONTEXT_FIRST resource_type *texture, UINT level, UINT filter);
HRESULT WINAPI D3DX(SaveTextureToMemory)(CONTEXT_FIRST resource_type *texture, image_kind kind, ID3D10Blob **out, UINT flags);
HRESULT WINAPI D3DX(ComputeNormalMap)(CONTEXT_FIRST DEVICE_KIND(Texture2D) *from, UINT flags, UINT channel, float amplitude, DEVICE_KIND(Texture2D) *to);
HRESULT WINAPI D3DX(SHProjectCubeMap)(CONTEXT_FIRST UINT order, DEVICE_KIND(Texture2D) *cube, float *red, float *green, float *blue);
HRESULT WINAPI D3DX(CompileFromMemory)(const char *source, SIZE_T size, const char *name, const shader_macro *defines, ID3DInclude *include,
	const char *entry, const char *profile, UINT flags, UINT effect_flags, thread_pump *pump, ID3D10Blob **code, ID3D10Blob **errors, HRESULT *result);
HRESULT WINAPI D3DX(PreprocessShaderFromMemory)(const char *source, SIZE_T size, const char *name, const shader_macro *defines, ID3DInclude *include,
	thread_pump *pump, ID3D10Blob **text, ID3D10Blob **errors, HRESULT *result);
HRESULT WINAPI D3DX(CreateThreadPump)(UINT io_threads, UINT process_threads, thread_pump **out);
HRESULT WINAPI D3DX(CreateAsyncMemoryLoader)(const void *data, SIZE_T size, data_loader **out);
HRESULT WINAPI D3DX(CreateAsyncTextureInfoProcessor)(image_info *info, data_processor **out);
HRESULT WINAPI D3DX(CreateAsyncTextureProcessor)(device_type *device, image_load_info *load, data_processor **out);
HRESULT WINAPI D3DX(CreateAsyncShaderResourceViewProcessor)(device_type *device, image_load_info *load, data_processor **out);
HRESULT WINAPI D3DX(CreateAsyncCompilerProcessor)(const char *name, const shader_macro *defines, ID3DInclude *include, const char *entry,
	const char *profile, UINT flags, UINT effect_flags, ID3D10Blob **code, ID3D10Blob **errors, data_processor **out);
HRESULT WINAPI D3DX(CreateAsyncShaderPreprocessProcessor)(const char *name, const shader_macro *defines, ID3DInclude *include, ID3D10Blob **text,
	ID3D10Blob **errors, data_processor **out);

/* Each of these takes its source from a file or a resource of a module, named in either character set. */
#define FROM_PLACES(name, before, after) \
	HRESULT WINAPI D3DX(name##FromFileA)(PASS before const char *path, PASS after); \
	HRESULT WINAPI D3DX(name##FromFileW)(PASS before const WCHAR *path, PASS after); \
	HRESULT WINAPI D3DX(name##FromResourceA)(PASS before HMODULE module, const char *resource, PASS after); \
	HRESULT WINAPI D3DX(name##FromResourceW)(PASS before HMODULE module, const WCHAR *resource, PASS after);
#define PASS(...) __VA_ARGS__
FROM_PLACES(GetImageInfo, (), (thread_pump *pump, image_info *info, HRESULT *result))
FROM_PLACES(CreateTexture, (device_type *device,), (image_load_info *load, thread_pump *pump, resource_type **texture, HRESULT *result))
FROM_PLACES(CreateShaderResourceView, (device_type *device,), (image_load_info *load, thread_pump *pump, view_type **view, HRESULT *result))
HRESULT WINAPI D3DX(SaveTextureToFileA)(CONTEXT_FIRST resource_type *texture, image_kind kind, const char *path);
HRESULT WINAPI D3DX(SaveTextureToFileW)(CONTEXT_FIRST resource_type *texture, image_kind kind, const WCHAR *path);
HRESULT WINAPI D3DX(CreateAsyncFileLoaderA)(const char *path, data_loader **out);
HRESULT WINAPI D3DX(CreateAsyncFileLoaderW)(const WCHAR *path, data_loader **out);
HRESULT WINAPI D3DX(CreateAsyncResourceLoaderA)(HMODULE module, const char *resource, data_loader **out);
HRESULT WINAPI D3DX(CreateAsyncResourceLoaderW)(HMODULE module, const WCHAR *resource, data_loader **out);
