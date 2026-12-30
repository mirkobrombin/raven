/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The resources of Direct3D 10 and 11, which pass through a copy of theirs that the processor can reach. */
#include "interop.h"

static const pixel_format formats[] = {
	{DXGI_FORMAT_R8G8B8A8_UNORM, 0x8058, GL_RGBA, GL_UNSIGNED_BYTE, 4}, {DXGI_FORMAT_R8G8B8A8_TYPELESS, 0x8058, GL_RGBA, GL_UNSIGNED_BYTE, 4},
	{DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0x8c43, GL_RGBA, GL_UNSIGNED_BYTE, 4}, {DXGI_FORMAT_B8G8R8A8_UNORM, 0x8058, 0x80e1, GL_UNSIGNED_BYTE, 4},
	{DXGI_FORMAT_B8G8R8A8_TYPELESS, 0x8058, 0x80e1, GL_UNSIGNED_BYTE, 4}, {DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, 0x8c43, 0x80e1, GL_UNSIGNED_BYTE, 4},
	{DXGI_FORMAT_B8G8R8X8_UNORM, 0x8058, 0x80e1, GL_UNSIGNED_BYTE, 4}, {DXGI_FORMAT_R10G10B10A2_UNORM, 0x8059, GL_RGBA, 0x8368, 4},
	{DXGI_FORMAT_R10G10B10A2_TYPELESS, 0x8059, GL_RGBA, 0x8368, 4}, {DXGI_FORMAT_R11G11B10_FLOAT, 0x8c3a, GL_RGB, 0x8c3b, 4},
	{DXGI_FORMAT_R16G16B16A16_FLOAT, 0x881a, GL_RGBA, 0x140b, 8}, {DXGI_FORMAT_R16G16B16A16_TYPELESS, 0x881a, GL_RGBA, 0x140b, 8},
	{DXGI_FORMAT_R16G16B16A16_UNORM, 0x805b, GL_RGBA, GL_UNSIGNED_SHORT, 8}, {DXGI_FORMAT_R32G32B32A32_FLOAT, 0x8814, GL_RGBA, GL_FLOAT, 16},
	{DXGI_FORMAT_R32G32B32A32_TYPELESS, 0x8814, GL_RGBA, GL_FLOAT, 16}, {DXGI_FORMAT_R32G32_FLOAT, 0x8230, 0x8227, GL_FLOAT, 8},
	{DXGI_FORMAT_R32_FLOAT, 0x822e, GL_RED, GL_FLOAT, 4}, {DXGI_FORMAT_R16G16_FLOAT, 0x822f, 0x8227, 0x140b, 4},
	{DXGI_FORMAT_R16G16_UNORM, 0x822c, 0x8227, GL_UNSIGNED_SHORT, 4}, {DXGI_FORMAT_R16_FLOAT, 0x822d, GL_RED, 0x140b, 2},
	{DXGI_FORMAT_R16_UNORM, 0x822a, GL_RED, GL_UNSIGNED_SHORT, 2}, {DXGI_FORMAT_R8G8_UNORM, 0x822b, 0x8227, GL_UNSIGNED_BYTE, 2},
	{DXGI_FORMAT_R8_UNORM, 0x8229, GL_RED, GL_UNSIGNED_BYTE, 1},
};

static const pixel_format *find_format(DXGI_FORMAT wanted)
{
	UINT index;
	for (index = 0; index < ARRAYSIZE(formats); ++index)
		if (formats[index].direct == (UINT)wanted)
			return &formats[index];
	return NULL;
}

static ID3D11Resource *resource_of(const object *of) { return (ID3D11Resource *)of->resource; }
static ID3D11Resource *copy_of(const object *of) { return (ID3D11Resource *)of->copy; }

static BOOL open_flat(device *self, object *of, ID3D11Texture2D *texture)
{
	D3D11_TEXTURE2D_DESC about;
	ID3D11Texture2D_GetDesc(texture, &about);
	if (about.Usage != D3D11_USAGE_DEFAULT || about.SampleDesc.Count != 1 || !(of->format = find_format(about.Format)))
		return FALSE;
	of->width = about.Width;
	of->height = about.Height;
	of->slices = about.ArraySize;
	of->levels = about.MipLevels;
	about.Usage = D3D11_USAGE_STAGING;
	about.BindFlags = about.MiscFlags = 0;
	about.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
	return SUCCEEDED(ID3D11Device_CreateTexture2D(self->eleven, &about, NULL, (ID3D11Texture2D **)&of->copy));
}

static BOOL open_solid(device *self, object *of, ID3D11Texture3D *texture)
{
	D3D11_TEXTURE3D_DESC about;
	ID3D11Texture3D_GetDesc(texture, &about);
	if (about.Usage != D3D11_USAGE_DEFAULT || !(of->format = find_format(about.Format)))
		return FALSE;
	of->width = about.Width;
	of->height = about.Height;
	of->slices = about.Depth;
	of->levels = about.MipLevels;
	of->solid = TRUE;
	about.Usage = D3D11_USAGE_STAGING;
	about.BindFlags = about.MiscFlags = 0;
	about.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
	return SUCCEEDED(ID3D11Device_CreateTexture3D(self->eleven, &about, NULL, (ID3D11Texture3D **)&of->copy));
}

static BOOL open_buffer(device *self, object *of, ID3D11Buffer *buffer)
{
	D3D11_BUFFER_DESC about;
	ID3D11Buffer_GetDesc(buffer, &about);
	if (about.Usage != D3D11_USAGE_DEFAULT)
		return FALSE;
	of->bytes = about.ByteWidth;
	of->levels = of->slices = 1;
	about.Usage = D3D11_USAGE_STAGING;
	about.BindFlags = about.MiscFlags = about.StructureByteStride = 0;
	about.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
	return SUCCEEDED(ID3D11Device_CreateBuffer(self->eleven, &about, NULL, (ID3D11Buffer **)&of->copy));
}
