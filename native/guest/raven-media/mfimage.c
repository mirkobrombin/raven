/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: how the lines of an image lie in memory, and the media buffers that hold images: in memory, in a
 * Direct3D 11 texture, and a part of another buffer. */
#include "mfplat.h"
#include <d3d11.h>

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
