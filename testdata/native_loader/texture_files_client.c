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

/* Which bits of a filter are refused, and where. */
static void filters(void)
{
	static const DWORD words[] = {0, 1, 2, 3, 4, 5, 6, 0xff, 0x101, 0x201, 0x8001, 0x10001, 0x20001, 0x40001, 0x80001, 0x100001, 0x180001, 0x200001, 0x400001, 0x600001, 0x800001, 0x1000001,
		0x2000001, 0x4000001, 0x8000001, 0x10000001, 0x20000001, 0x40000001, 0x80000001, 0x7c000003, 0xff800001, 0xfffffffe, 0xfffffffd, 0xffff, 0x7c000000, 0xffffffff};
	for (int at = 0; at < ARRAYSIZE(words); ++at) {
		IDirect3DTexture9 *texture = NULL, *flat = NULL;
		IDirect3DVolumeTexture9 *deep = NULL;
		IDirect3DSurface9 *surface = NULL, *other = NULL;
		static const RECT rect = {0, 0, 4, 4};
		static DWORD pixels[16];
		IDirect3DDevice9_CreateTexture(device, 8, 8, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &texture, NULL);
		IDirect3DDevice9_CreateVolumeTexture(device, 4, 4, 4, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &deep, NULL);
		IDirect3DDevice9_CreateOffscreenPlainSurface(device, 8, 8, D3DFMT_A8R8G8B8, D3DPOOL_SCRATCH, &surface, NULL);
		IDirect3DDevice9_CreateOffscreenPlainSurface(device, 4, 4, D3DFMT_A8R8G8B8, D3DPOOL_SCRATCH, &other, NULL);
		note("filter %x", words[at]);
		note(": levels %x", (UINT)D3DXFilterTexture((IDirect3DBaseTexture9 *)texture, NULL, 0, words[at]));
		note(" last %x", (UINT)D3DXFilterTexture((IDirect3DBaseTexture9 *)texture, NULL, 3, words[at]));
		note(" deep %x", (UINT)D3DXFilterTexture((IDirect3DBaseTexture9 *)deep, NULL, 0, words[at]));
		note(" memory %x", (UINT)D3DXLoadSurfaceFromMemory(surface, NULL, NULL, pixels, D3DFMT_A8R8G8B8, 16, NULL, &rect, words[at], 0));
		note(" same %x", (UINT)D3DXLoadSurfaceFromMemory(other, NULL, NULL, pixels, D3DFMT_A8R8G8B8, 16, NULL, &rect, words[at], 0));
		note(" surface %x", (UINT)D3DXLoadSurfaceFromSurface(surface, NULL, NULL, other, NULL, NULL, words[at], 0));
		const UINT size = make_file(4, 4, 0, 2, 32, 0, 0);
		note(" file %x", (UINT)D3DXLoadSurfaceFromFileInMemory(surface, NULL, NULL, &file, size, NULL, words[at], 0, NULL));
		HRESULT status = D3DXCreateTextureFromFileInMemoryEx(device, &file, size, 16, 16, 0, 0, 0, D3DPOOL_SYSTEMMEM, words[at], D3DX_DEFAULT, 0, NULL, NULL, &flat);
		note(" texture %x", (UINT)status);
		if (SUCCEEDED(status))
			IDirect3DTexture9_Release(flat);
		status = D3DXCreateTextureFromFileInMemoryEx(device, &file, size, 16, 16, 0, 0, 0, D3DPOOL_SYSTEMMEM, D3DX_FILTER_POINT, words[at], 0, NULL, NULL, &flat);
		note(" its levels %x", (UINT)status);
		if (SUCCEEDED(status)) {
			note_texture((IDirect3DBaseTexture9 *)flat, TRUE);
			IDirect3DTexture9_Release(flat);
		}
		note("\n");
		IDirect3DTexture9_Release(texture);
		IDirect3DVolumeTexture9_Release(deep);
		IDirect3DSurface9_Release(surface);
		IDirect3DSurface9_Release(other);
	}
}

/* Levels of a file that are left out, and what is told of the file then. */
static void skipped_levels(void)
{
	for (UINT kind = 0; kind < 3; ++kind)
		for (UINT skip = 0; skip < 6; ++skip)
			for (UINT asked = 0; asked < 3; ++asked) {
				static const UINT sizes[] = {D3DX_DEFAULT, D3DX_FROM_FILE, 16};
				const UINT size = kind == 0 ? make_file(12, 8, 0, 4, 32, 0, 0) : kind == 1 ? make_file(8, 8, 0, 3, 0, D3DFMT_DXT1, 0) : make_file(8, 8, 0, 4, 32, 0, DDS_CUBE | DDS_FACES);
				IDirect3DBaseTexture9 *texture = NULL;
				D3DXIMAGE_INFO info;
				memset(&info, 0, sizeof info);
				const DWORD filter = D3DX_SKIP_DDS_MIP_LEVELS(skip, D3DX_FILTER_POINT);
				const HRESULT status = kind == 2 ?
					D3DXCreateCubeTextureFromFileInMemoryEx(device, &file, size, sizes[asked], asked == 1 ? D3DX_FROM_FILE : D3DX_DEFAULT, 0, 0, D3DPOOL_SYSTEMMEM, D3DX_FILTER_POINT, filter, 0, &info, NULL, (void *)&texture) :
					D3DXCreateTextureFromFileInMemoryEx(device, &file, size, sizes[asked], sizes[asked], asked == 1 ? D3DX_FROM_FILE : D3DX_DEFAULT, 0, 0, D3DPOOL_SYSTEMMEM, D3DX_FILTER_POINT, filter, 0, &info, NULL, (void *)&texture);
				note("skip %d %d %d:", kind, skip, asked);
				note(" %x", (UINT)status);
				note_info(&info);
				if (SUCCEEDED(status)) {
					note_texture(texture, TRUE);
					IDirect3DBaseTexture9_Release(texture);
				}
				note("\n");
			}
}

/* Cubes whose faces are not square. */
static void odd_cubes(void)
{
	static const UINT table[][3] = {{4, 2, 1}, {2, 4, 1}, {4, 2, 3}, {5, 3, 0}};
	for (int at = 0; at < ARRAYSIZE(table); ++at)
		for (int way = 0; way < 3; ++way) {
			static const DWORD ways[] = {D3DX_FILTER_NONE, D3DX_FILTER_POINT, D3DX_DEFAULT};
			const UINT size = make_file(table[at][0], table[at][1], 0, table[at][2], 32, 0, DDS_CUBE | DDS_FACES);
			IDirect3DCubeTexture9 *texture = NULL;
			D3DXIMAGE_INFO info;
			memset(&info, 0, sizeof info);
			const HRESULT status = D3DXCreateCubeTextureFromFileInMemoryEx(device, &file, size, way ? D3DX_DEFAULT_NONPOW2 : D3DX_DEFAULT, way ? 0 : 1, 0, 0, D3DPOOL_SYSTEMMEM, ways[way], D3DX_DEFAULT, 0, &info, NULL, &texture);
			note("odd cube %d %d: %x", at, way, (UINT)status);
			note_info(&info);
			if (SUCCEEDED(status)) {
				note_texture((IDirect3DBaseTexture9 *)texture, TRUE);
				IDirect3DCubeTexture9_Release(texture);
			}
			note("\n");
		}
	for (DWORD faces = 0; faces < 7; ++faces) {
		const UINT size = make_file(4, 4, 0, 1, 32, 0, DDS_CUBE | (DDS_FACES & ~(0x400u << faces)));
		IDirect3DCubeTexture9 *cube = NULL;
		IDirect3DTexture9 *flat = NULL;
		D3DXIMAGE_INFO info;
		memset(&info, 0, sizeof info);
		note("faces %d", faces);
		note(": %x", (UINT)D3DXGetImageInfoFromFileInMemory(&file, size, &info));
		note_info(&info);
		note(" cube %x", (UINT)D3DXCreateCubeTextureFromFileInMemory(device, &file, size, &cube));
		note(" flat %x\n", (UINT)D3DXCreateTextureFromFileInMemory(device, &file, size, &flat));
		if (cube)
			IDirect3DCubeTexture9_Release(cube);
		if (flat)
			IDirect3DTexture9_Release(flat);
	}
}

/* The filter used when none is told, and the levels of textures the program cannot reach. */
static void own_levels(void)
{
	static const UINT table[][2] = {{8, 8}, {6, 6}, {8, 5}, {3, 1}, {16, 2}};
	static const DWORD ways[] = {D3DX_DEFAULT, D3DX_FILTER_BOX, D3DX_FILTER_TRIANGLE, D3DX_FILTER_LINEAR, D3DX_FILTER_POINT, D3DX_FILTER_NONE};
	for (int at = 0; at < ARRAYSIZE(table); ++at)
		for (int way = 0; way < ARRAYSIZE(ways); ++way) {
			IDirect3DTexture9 *texture = NULL;
			D3DLOCKED_RECT locked;
			IDirect3DDevice9_CreateTexture(device, table[at][0], table[at][1], 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_SCRATCH, &texture, NULL);
			for (UINT level = 0; level < IDirect3DTexture9_GetLevelCount(texture); ++level) {
				IDirect3DTexture9_LockRect(texture, level, &locked, NULL, 0);
				for (UINT y = 0; y < max(table[at][1] >> level, 1); ++y)
					for (UINT x = 0; x < max(table[at][0] >> level, 1); ++x)
						((DWORD *)((BYTE *)locked.pBits + y * locked.Pitch))[x] = level ? 0 : (x * 0x1f1d2b + y * 0x2b0711 + 0x40000000) ^ (x & y & 1 ? 0xffffff : 0);
				IDirect3DTexture9_UnlockRect(texture, level);
			}
			note("levels %d", at);
			note(" %x", ways[way]);
			note(": %x", (UINT)D3DXFilterTexture((IDirect3DBaseTexture9 *)texture, NULL, 0, ways[way]));
			note_texture((IDirect3DBaseTexture9 *)texture, TRUE);
			IDirect3DTexture9_LockRect(texture, 1, &locked, NULL, D3DLOCK_READONLY);
			note(" first %x\n", *(DWORD *)locked.pBits);
			IDirect3DTexture9_UnlockRect(texture, 1);
			IDirect3DTexture9_Release(texture);
		}
	static const struct { DWORD usage; D3DFORMAT format; } far_ones[] = {{0, D3DFMT_A8R8G8B8}, {D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8}, {D3DUSAGE_DYNAMIC, D3DFMT_X8R8G8B8}, {0, D3DFMT_R5G6B5}, {0, D3DFMT_DXT1}};
	for (int at = 0; at < ARRAYSIZE(far_ones); ++at) {
		IDirect3DTexture9 *texture = NULL;
		note("far %d", at);
		note(" %x", (UINT)IDirect3DDevice9_CreateTexture(device, 16, 16, 0, far_ones[at].usage, far_ones[at].format, D3DPOOL_DEFAULT, &texture, NULL));
		for (int way = 0; way < ARRAYSIZE(ways); ++way)
			note(" %x", (UINT)D3DXFilterTexture((IDirect3DBaseTexture9 *)texture, NULL, 0, ways[way]));
		note("\n");
		IDirect3DTexture9_Release(texture);
	}
}

static void WINAPI tell_place(D3DXVECTOR4 *out, const D3DXVECTOR3 *place, const D3DXVECTOR3 *texel, void *own)
{
	const int *const kind = own;
	*out = *kind == 0 ? (D3DXVECTOR4){place->x * 0.5f + 0.5f, place->y * 0.5f + 0.5f, place->z * 0.5f + 0.5f, 1} : (D3DXVECTOR4){texel->x, texel->y, texel->z, 1};
}
static void WINAPI tell_flat(D3DXVECTOR4 *out, const D3DXVECTOR2 *place, const D3DXVECTOR2 *texel, void *own)
{
	(void)own;
	*out = (D3DXVECTOR4){place->x, place->y, texel->x, texel->y};
}

/* Textures a program's function fills. */
static void filled(void)
{
	for (int kind = 0; kind < 2; ++kind) {
		IDirect3DCubeTexture9 *cube;
		IDirect3DDevice9_CreateCubeTexture(device, 4, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &cube, NULL);
		note("cube %d", kind);
		note(": %x", (UINT)D3DXFillCubeTexture(cube, tell_place, &kind));
		note_texture((IDirect3DBaseTexture9 *)cube, TRUE);
		for (UINT face = 0; face < 6; ++face) {
			D3DLOCKED_RECT locked;
			IDirect3DCubeTexture9_LockRect(cube, face, 0, &locked, NULL, D3DLOCK_READONLY);
			note(" %x", *(DWORD *)locked.pBits);
			IDirect3DCubeTexture9_UnlockRect(cube, face, 0);
		}
		note("\n");
		IDirect3DCubeTexture9_Release(cube);
	}
	static const struct { D3DFORMAT format; DWORD usage; D3DPOOL pool; } kinds[] = {{D3DFMT_A8R8G8B8, 0, D3DPOOL_SYSTEMMEM}, {D3DFMT_A8R8G8B8, 0, D3DPOOL_DEFAULT},
		{D3DFMT_R5G6B5, 0, D3DPOOL_SCRATCH}, {D3DFMT_A8L8, 0, D3DPOOL_SCRATCH}, {D3DFMT_DXT1, 0, D3DPOOL_SCRATCH}, {D3DFMT_D16_LOCKABLE, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT},
		{D3DFMT_D24S8, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT}, {D3DFMT_A8R8G8B8, D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT}};
	for (int at = 0; at < ARRAYSIZE(kinds); ++at) {
		IDirect3DTexture9 *texture = NULL;
		note("fill %d", at);
		note(" %x", (UINT)IDirect3DDevice9_CreateTexture(device, 8, 8, 1, kinds[at].usage, kinds[at].format, kinds[at].pool, &texture, NULL));
		note(":");
		if (texture) {
			note(" %x", (UINT)D3DXFillTexture(texture, tell_flat, NULL));
			note_texture((IDirect3DBaseTexture9 *)texture, kinds[at].pool != D3DPOOL_DEFAULT);
			IDirect3DTexture9_Release(texture);
		}
		note("\n");
	}
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	IDirect3D9 *const direct3d = Direct3DCreate9(D3D_SDK_VERSION);
	const HWND window = CreateWindowExA(0, "STATIC", "text", WS_OVERLAPPED, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
	D3DPRESENT_PARAMETERS presented = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = window, .BackBufferWidth = 64, .BackBufferHeight = 64};
	HRESULT status = IDirect3D9_CreateDevice(direct3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &presented, &device);
	if (FAILED(status))
		status = IDirect3D9_CreateDevice(direct3d, 0, D3DDEVTYPE_NULLREF, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &presented, &device);
	note("device %x\n", (UINT)status);
	if (device) {
		short_files();
		filters();
		skipped_levels();
		odd_cubes();
		own_levels();
		filled();
	}
	measured_end();
}
