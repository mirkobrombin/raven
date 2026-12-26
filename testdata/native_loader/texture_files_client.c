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
