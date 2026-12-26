/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Textures made of files, made smaller and filled by programs: what the helper library of Direct3D 9 reads, refuses and tells of them. */
#define COBJMACROS
#include <windows.h>
#include <d3dx9.h>
#include "measured_lines.h"

#ifndef SHOW_LINES
#include "texture_files_answers.inc"
#endif

enum { DDS_FOURCC = 4, DDS_RGB = 0x40, DDS_CUBE = 0x200, DDS_FACES = 0xfc00, DDS_VOLUME = 0x200000 };

typedef struct {
	DWORD magic, size, flags, height, width, pitch, depth, levels, spare[11];
	DWORD form_size, form_flags, letters, bits, red, green, blue, alpha;
	DWORD caps, caps2, more[3];
	BYTE bytes[8192];
} dds_file;

static IDirect3DDevice9 *device;
static dds_file file;

/* A file whose bytes count up; the size is that of all it should hold. */
static UINT make_file(UINT width, UINT height, UINT depth, UINT levels, UINT bits, DWORD letters, DWORD caps2)
{
	UINT size = 0;
	memset(&file, 0, sizeof file);
	file.magic = MAKEFOURCC('D', 'D', 'S', ' ');
	file.size = 124;
	file.flags = 0x1007 | (levels ? 0x20000 : 0) | (depth ? 0x800000 : 0);
	file.width = width;
	file.height = height;
	file.depth = depth;
	file.levels = levels;
	file.form_size = 32;
	file.form_flags = letters ? DDS_FOURCC : DDS_RGB;
	file.letters = letters;
	file.bits = bits;
	if (bits == 16) {
		file.red = 0xf800;
		file.green = 0x7e0;
		file.blue = 0x1f;
	} else if (bits) {
		file.red = 0xff0000;
		file.green = 0xff00;
		file.blue = 0xff;
	}
	file.caps = 0x1000 | (levels > 1 ? 0x400008 : 0);
	file.caps2 = caps2;
	for (UINT level = 0; level < max(levels, 1); ++level) {
		const UINT across = max(width >> level, 1), down = max(height >> level, 1);
		size += (letters ? (across + 3) / 4 * ((down + 3) / 4) * (letters == D3DFMT_DXT1 ? 8 : 16) : across * down * bits / 8) * max(depth >> level, 1);
	}
	if (caps2 & DDS_CUBE)
		size *= 6;
	for (UINT at = 0; at < sizeof file.bytes; ++at)
		file.bytes[at] = at * 7 + (at >> 4);
	return size + FIELD_OFFSET(dds_file, bytes);
}

static void note_info(const D3DXIMAGE_INFO *info)
{
	note(" info %dx%dx%d", info->Width, info->Height, info->Depth);
	note(" levels %d format %x kind %d", info->MipLevels, info->Format, info->ResourceType);
	note(" file %d", info->ImageFileFormat);
}

static UINT sum_of(const BYTE *bytes, UINT row, UINT rows, UINT pitch, UINT sum)
{
	for (UINT y = 0; y < rows; ++y)
		for (UINT x = 0; x < row; ++x)
			sum = (sum ^ bytes[y * pitch + x]) * 16777619;
	return sum;
}

static UINT bits_of(D3DFORMAT format) { return format == D3DFMT_R5G6B5 || format == D3DFMT_A1R5G5B5 || format == D3DFMT_X1R5G5B5 || format == D3DFMT_A8L8 ? 16 : format == D3DFMT_L8 ? 8 : 32; }

/* The shape of a texture and the sums of what is in it. */
static void note_texture(IDirect3DBaseTexture9 *texture, BOOL pixels)
{
	const D3DRESOURCETYPE type = IDirect3DBaseTexture9_GetType(texture);
	const UINT levels = IDirect3DBaseTexture9_GetLevelCount(texture);
	note(" levels %d", levels);
	for (UINT face = 0; face < (type == D3DRTYPE_CUBETEXTURE ? 6 : 1); ++face)
		for (UINT level = 0; level < levels; ++level) {
			D3DSURFACE_DESC about;
			D3DLOCKED_RECT locked;
			HRESULT status;
			if (type == D3DRTYPE_CUBETEXTURE) {
				IDirect3DCubeTexture9_GetLevelDesc((IDirect3DCubeTexture9 *)texture, level, &about);
				status = pixels ? IDirect3DCubeTexture9_LockRect((IDirect3DCubeTexture9 *)texture, face, level, &locked, NULL, D3DLOCK_READONLY) : E_FAIL;
			} else {
				IDirect3DTexture9_GetLevelDesc((IDirect3DTexture9 *)texture, level, &about);
				status = pixels ? IDirect3DTexture9_LockRect((IDirect3DTexture9 *)texture, level, &locked, NULL, D3DLOCK_READONLY) : E_FAIL;
			}
			if (!face && !level)
				note(" %dx%d format %x", about.Width, about.Height, about.Format);
			if (FAILED(status))
				continue;
			const BOOL blocks = about.Format == D3DFMT_DXT1;
			note(" %x", sum_of(locked.pBits, blocks ? (about.Width + 3) / 4 * 8 : about.Width * bits_of(about.Format) / 8, blocks ? (about.Height + 3) / 4 : about.Height, locked.Pitch, 0x811c9dc5));
			if (type == D3DRTYPE_CUBETEXTURE)
				IDirect3DCubeTexture9_UnlockRect((IDirect3DCubeTexture9 *)texture, face, level);
			else
				IDirect3DTexture9_UnlockRect((IDirect3DTexture9 *)texture, level);
		}
}

/* Files that end too soon, or whose header is not quite right. */
static void short_files(void)
{
	static const struct { const char *name; UINT width, height, depth, levels, bits; DWORD letters, caps2; } kinds[] = {
		{"plain", 4, 4, 0, 0, 32, 0, 0}, {"levels", 8, 4, 0, 4, 32, 0, 0}, {"blocks", 8, 8, 0, 4, 0, D3DFMT_DXT1, 0}, {"small", 4, 4, 0, 3, 24, 0, 0},
		{"cube", 4, 4, 0, 3, 32, 0, DDS_CUBE | DDS_FACES}, {"deep", 4, 4, 4, 3, 32, 0, DDS_VOLUME}, {"16 bits", 4, 4, 0, 0, 16, 0, 0}, {"too many", 4, 4, 0, 9, 32, 0, 0}
	};
	for (int at = 0; at < ARRAYSIZE(kinds); ++at) {
		const UINT whole = make_file(kinds[at].width, kinds[at].height, kinds[at].depth, kinds[at].levels, kinds[at].bits, kinds[at].letters, kinds[at].caps2);
		const UINT header = FIELD_OFFSET(dds_file, bytes);
		const UINT sizes[] = {whole, whole + 5, whole - 1, whole - 5, header + (whole - header) / 2, header + 4, header, header - 1, 20};
		for (int cut = 0; cut < ARRAYSIZE(sizes); ++cut) {
			D3DXIMAGE_INFO info;
			IDirect3DBaseTexture9 *texture = NULL;
			memset(&info, 0, sizeof info);
			note("%s %d:", kinds[at].name, cut);
			HRESULT status = D3DXGetImageInfoFromFileInMemory(&file, sizes[cut], &info);
			note(" %x", (UINT)status);
			if (SUCCEEDED(status))
				note_info(&info);
			if (kinds[at].caps2 & DDS_CUBE)
				status = D3DXCreateCubeTextureFromFileInMemoryEx(device, &file, sizes[cut], D3DX_DEFAULT, D3DX_DEFAULT, 0, 0, D3DPOOL_SYSTEMMEM, D3DX_DEFAULT, D3DX_DEFAULT, 0, NULL, NULL, (void *)&texture);
			else if (kinds[at].caps2 & DDS_VOLUME)
				status = D3DXCreateVolumeTextureFromFileInMemoryEx(device, &file, sizes[cut], D3DX_DEFAULT, D3DX_DEFAULT, D3DX_DEFAULT, D3DX_DEFAULT, 0, 0, D3DPOOL_SYSTEMMEM, D3DX_DEFAULT, D3DX_DEFAULT, 0, NULL, NULL, (void *)&texture);
			else
				status = D3DXCreateTextureFromFileInMemoryEx(device, &file, sizes[cut], D3DX_DEFAULT, D3DX_DEFAULT, D3DX_DEFAULT, 0, 0, D3DPOOL_SYSTEMMEM, D3DX_DEFAULT, D3DX_DEFAULT, 0, NULL, NULL, (void *)&texture);
			note(" made %x", (UINT)status);
			if (SUCCEEDED(status) && texture) {
				if (!(kinds[at].caps2 & DDS_VOLUME))
					note_texture(texture, TRUE);
				IDirect3DBaseTexture9_Release(texture);
			}
			IDirect3DSurface9 *surface = NULL;
			if (!at || at == 2) {
				IDirect3DDevice9_CreateOffscreenPlainSurface(device, 4, 4, D3DFMT_A8R8G8B8, D3DPOOL_SCRATCH, &surface, NULL);
				note(" surface %x", (UINT)D3DXLoadSurfaceFromFileInMemory(surface, NULL, NULL, &file, sizes[cut], NULL, D3DX_FILTER_POINT, 0, NULL));
				IDirect3DSurface9_Release(surface);
			}
			note("\n");
		}
	}
}
