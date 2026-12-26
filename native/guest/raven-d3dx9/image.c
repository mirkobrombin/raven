/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Image files read: DDS, Targa, the portable maps and Radiance here, bitmaps, JPEG and PNG through the system's codecs. */
#include "d3dx.h"

#include <wincodec.h>

#define FOURCC(a, b, c, d) ((DWORD)(a) | (DWORD)(b) << 8 | (DWORD)(c) << 16 | (DWORD)(d) << 24)

typedef struct {
	DWORD size, flags, fourcc, bits, red, green, blue, alpha;
} dds_format;

typedef struct {
	DWORD magic, size, flags, height, width, pitch, depth, levels, reserved[11];
	dds_format format;
	DWORD caps, caps2, caps3, caps4, last;
} dds_header;

enum { DDS_ALPHA = 1, DDS_ONLY_ALPHA = 2, DDS_FOURCC = 4, DDS_INDEXED = 0x20, DDS_RGB = 0x40, DDS_GRAY = 0x20000, DDS_SIGNED = 0x80000 };
enum { DDS_CUBE = 0x200, DDS_ALL_FACES = 0xfc00, DDS_VOLUME = 0x200000 };

static UINT64 mask_of(const pixel_format *format, int channel)
{
	return format->bits[channel] ? ((1ull << format->bits[channel]) - 1) << format->shifts[channel] : 0;
}

/* The format the eight numbers of a DDS file describe. */
D3DFORMAT dds_pixels(const DWORD numbers[8])
{
	const dds_format own = {numbers[0], numbers[1], numbers[2], numbers[3], numbers[4], numbers[5], numbers[6], numbers[7]}, *const format = &own;
	if (format->flags & DDS_FOURCC)
		return format_of((D3DFORMAT)format->fourcc) ? (D3DFORMAT)format->fourcc : D3DFMT_UNKNOWN;
	if (format->flags & DDS_INDEXED)
		return format->bits == 8 ? D3DFMT_P8 : D3DFMT_UNKNOWN;
	const DWORD alpha = format->flags & (DDS_ALPHA | DDS_ONLY_ALPHA) || format->flags & DDS_SIGNED ? format->alpha : 0;
	static const D3DFORMAT choices[] = {D3DFMT_A8R8G8B8, D3DFMT_X8R8G8B8, D3DFMT_A8B8G8R8, D3DFMT_X8B8G8R8, D3DFMT_R8G8B8, D3DFMT_R5G6B5,
		D3DFMT_X1R5G5B5, D3DFMT_A1R5G5B5, D3DFMT_A4R4G4B4, D3DFMT_X4R4G4B4, D3DFMT_R3G3B2, D3DFMT_A8R3G3B2, D3DFMT_A2R10G10B10,
		D3DFMT_A2B10G10R10, D3DFMT_G16R16, D3DFMT_A8, D3DFMT_L8, D3DFMT_L16, D3DFMT_A8L8, D3DFMT_A4L4, D3DFMT_V8U8, D3DFMT_Q8W8V8U8,
		D3DFMT_V16U16, D3DFMT_L6V5U5, D3DFMT_X8L8V8U8, D3DFMT_A2W10V10U10};
	for (size_t index = 0; index < COUNT(choices); ++index) {
		const pixel_format *const own = format_of(choices[index]);
		if (own->bytes * 8u != format->bits || !own->is_signed != !(format->flags & DDS_SIGNED) ||
			(own->kind == PIXEL_GRAY) != !!(format->flags & DDS_GRAY))
			continue;
		const BOOL only_alpha = own->id == D3DFMT_A8;
		if (only_alpha != !!(format->flags & DDS_ONLY_ALPHA) || mask_of(own, 0) != alpha)
			continue;
		if (only_alpha || (mask_of(own, 1) == format->red && (own->kind == PIXEL_GRAY ||
			(mask_of(own, 2) == format->green && mask_of(own, 3) == format->blue))))
			return own->id;
	}
	return D3DFMT_UNKNOWN;
}

/* A side of a level; files may name more levels than there are sizes. */
static UINT side_at(UINT side, UINT level)
{
	return level < 32 && side >> level ? side >> level : 1;
}

static size_t level_size(const image_file *file, UINT level)
{
	const UINT width = side_at(file->info.Width, level), height = side_at(file->info.Height, level), depth = side_at(file->info.Depth, level);
	return (size_t)row_bytes(file->format, width) * row_count(file->format, height) * depth;
}

static HRESULT open_dds(const BYTE *data, UINT size, image_file *out)
{
	dds_header header;
	if (size < sizeof header)
		return D3DXERR_INVALIDDATA;
	memcpy(&header, data, sizeof header);
	D3DXIMAGE_INFO *const info = &out->info;
	info->Width = header.width;
	info->Height = header.height;
	info->Depth = 1;
	info->MipLevels = MAX(header.levels, 1);
	info->ImageFileFormat = D3DXIFF_DDS;
	info->ResourceType = D3DRTYPE_TEXTURE;
	info->Format = dds_pixels((const DWORD *)&header.format);
	if (header.size != 124 || info->Format == D3DFMT_UNKNOWN || !info->Width || !info->Height || info->Width > 1 << 16 || info->Height > 1 << 16)
		return D3DXERR_INVALIDDATA;
	if (header.caps2 & DDS_VOLUME) {
		info->Depth = MIN(MAX(header.depth, 1), 1 << 12);
		info->ResourceType = D3DRTYPE_VOLUMETEXTURE;
	} else if (header.caps2 & DDS_CUBE) {
		if ((header.caps2 & DDS_ALL_FACES) != DDS_ALL_FACES)
			return D3DXERR_INVALIDDATA;
		info->ResourceType = D3DRTYPE_CUBETEXTURE;
	}
	out->format = format_of(info->Format);
	out->bits = data + sizeof header;
	out->size = size - sizeof header;
	out->row_pitch = row_bytes(out->format, info->Width);
	if (info->Format == D3DFMT_P8) {
		if (out->size < sizeof out->palette)
			return D3DXERR_INVALIDDATA;
		memcpy(out->palette, out->bits, sizeof out->palette);
		out->indexed = TRUE;
		out->bits += sizeof out->palette;
		out->size -= sizeof out->palette;
	}
	/* A file cut short gives nothing, not even the levels it holds. */
	const size_t most = out->size / (info->ResourceType == D3DRTYPE_CUBETEXTURE ? 6 : 1);
	size_t whole = 0;
	for (UINT level = 0; level < info->MipLevels; ++level) {
		whole += level_size(out, level);
		if (whole > most)
			return D3DXERR_INVALIDDATA;
	}
	return D3D_OK;
}

BOOL image_level(const image_file *file, UINT face, UINT level, picture *out)
{
	if (level >= file->info.MipLevels || (face && file->info.ResourceType != D3DRTYPE_CUBETEXTURE) || face > 5)
		return FALSE;
	size_t place = 0, whole = 0;
	for (UINT before = 0; before < file->info.MipLevels; ++before) {
		if (before < level)
			place += level_size(file, before);
		whole += level_size(file, before);
	}
	memset(out, 0, sizeof *out);
	out->format = file->format;
	out->width = out->whole_width = side_at(file->info.Width, level);
	out->height = out->whole_height = side_at(file->info.Height, level);
	out->depth = side_at(file->info.Depth, level);
	out->row_pitch = level ? row_bytes(file->format, out->width) : file->row_pitch;
	out->slice_pitch = out->row_pitch * row_count(file->format, out->height);
	out->bits = (BYTE *)file->bits + face * whole + place;
	out->palette = file->indexed ? file->palette : NULL;
	return TRUE;
}

/* Room for the pixels made of a file that has them in another form. */
static BOOL make_room(image_file *out, D3DFORMAT format, UINT width, UINT height, D3DXIMAGE_FILEFORMAT kind, BOOL pixels)
{
	out->format = format_of(format);
	out->info.Width = width;
	out->info.Height = height;
	out->info.Depth = out->info.MipLevels = 1;
	out->info.Format = format;
	out->info.ResourceType = D3DRTYPE_TEXTURE;
	out->info.ImageFileFormat = kind;
	if (!out->format || !width || !height || width > 1 << 16 || height > 1 << 16)
		return FALSE;
	out->row_pitch = row_bytes(out->format, width);
	if (!pixels)
		return TRUE;
	out->bits = out->made = ALLOC((size_t)out->row_pitch * height);
	return out->made != NULL;
}

/* Targa. */

static UINT little(const BYTE *at)
{
	return at[0] | at[1] << 8;
}

static HRESULT open_targa(const BYTE *data, UINT size, BOOL pixels, image_file *out)
{
	if (size < 18)
		return D3DXERR_INVALIDDATA;
	const UINT kind = data[2] & 7, map_first = little(data + 3), map_length = little(data + 5), map_bits = data[7], depth = data[16], how = data[17];
	const UINT width = little(data + 12), height = little(data + 14), bytes = depth / 8, map_bytes = (map_bits + 7) / 8;
	const BOOL mapped = data[1] == 1, runs = (data[2] & 8) != 0;
	D3DFORMAT format = D3DFMT_UNKNOWN;
	if (data[1] > 1 || data[2] & 0xf0 || !width || !height || how & 0xc0)
		return D3DXERR_INVALIDDATA;
	if (kind == 1 && mapped && depth == 8 && (map_bits == 15 || map_bits == 16 || map_bits == 24 || map_bits == 32) && map_first + map_length <= 256)
		format = D3DFMT_P8;
	else if (kind == 2)
		format = depth == 32 ? how & 15 ? D3DFMT_A8R8G8B8 : D3DFMT_X8R8G8B8 : depth == 24 ? D3DFMT_R8G8B8 :
			depth == 16 && how & 15 ? D3DFMT_A1R5G5B5 : depth == 15 || depth == 16 ? D3DFMT_X1R5G5B5 : D3DFMT_UNKNOWN;
	else if (kind == 3)
		format = depth == 8 ? D3DFMT_L8 : depth == 16 ? how & 15 ? D3DFMT_A8L8 : D3DFMT_L16 : D3DFMT_UNKNOWN;
	if (format == D3DFMT_UNKNOWN)
		return D3DXERR_INVALIDDATA;
	const UINT unit = depth == 15 ? 2 : bytes;
	if (!make_room(out, format, width, height, D3DXIFF_TGA, pixels))
		return pixels && out->format ? E_OUTOFMEMORY : D3DXERR_INVALIDDATA;
	const BYTE *at = data + 18 + data[0], *const end = data + size;
	if (at > end || (size_t)(end - at) < (mapped ? (size_t)map_length * map_bytes : 0))
		return D3DXERR_INVALIDDATA;
	if (format == D3DFMT_P8) {
		out->indexed = TRUE;
		for (UINT index = 0; index < map_length; ++index) {
			const BYTE *const entry = at + index * map_bytes;
			PALETTEENTRY *const own = &out->palette[map_first + index];
			if (map_bytes == 2) {
				const UINT value = little(entry);
				own->peRed = (BYTE)((value >> 10 & 31) * 255 / 31);
				own->peGreen = (BYTE)((value >> 5 & 31) * 255 / 31);
				own->peBlue = (BYTE)((value & 31) * 255 / 31);
				own->peFlags = 255;
			} else {
				own->peRed = entry[2];
				own->peGreen = entry[1];
				own->peBlue = entry[0];
				own->peFlags = map_bytes == 4 ? entry[3] : 255;
			}
		}
	}
	if (!pixels)
		return D3D_OK;
	at += mapped ? (size_t)map_length * map_bytes : 0;
	UINT left = 0;
	BOOL same = FALSE;
	const BYTE *value = NULL;
	for (UINT y = 0; y < height; ++y)
		for (UINT x = 0; x < width; ++x) {
			if (runs && !left) {
				if (at >= end)
					return D3DXERR_INVALIDDATA;
				same = *at & 0x80;
				left = (*at++ & 0x7f) + 1;
				value = NULL;
			}
			if (!runs || !same || !value) {
				if ((size_t)(end - at) < unit)
					return D3DXERR_INVALIDDATA;
				value = at;
				at += unit;
			}
			left -= runs;
			const UINT row = how & 0x20 ? y : height - 1 - y, column = how & 0x10 ? width - 1 - x : x;
			memcpy(out->made + (size_t)row * out->row_pitch + (size_t)column * unit, value, unit);
		}
	return D3D_OK;
}

/* The portable maps, whose headers are words, and Radiance. */

typedef struct {
	const BYTE *at, *end;
} reader;

static BOOL next_word(reader *from, char *out, UINT room)
{
	UINT length = 0;
	while (from->at < from->end && (*from->at <= ' ' || *from->at == '#'))
		if (*from->at++ == '#')
			while (from->at < from->end && *from->at != '\n')
				++from->at;
	while (from->at < from->end && *from->at > ' ') {
		if (length + 1 < room)
			out[length++] = (char)*from->at;
		++from->at;
	}
	out[length] = 0;
	return length != 0;
}

static BOOL next_number(reader *from, UINT *out)
{
	char word[24];
	*out = 0;
	if (!next_word(from, word, sizeof word))
		return FALSE;
	for (const char *at = word; *at; ++at) {
		if (*at < '0' || *at > '9')
			return FALSE;
		*out = *out * 10 + (UINT)(*at - '0');
	}
	return TRUE;
}

static HRESULT open_portable(const BYTE *data, UINT size, BOOL pixels, image_file *out)
{
	reader from = {data + 2, data + size};
	const BYTE kind = data[1];
	const BOOL floats = kind == 'F' || kind == 'f';
	UINT width, height, most = 255;
	char scale[24];
	if (!next_number(&from, &width) || !next_number(&from, &height) || (floats ? !next_word(&from, scale, sizeof scale) : !next_number(&from, &most)) ||
		!most || most > 65535)
		return D3DXERR_INVALIDDATA;
	const D3DFORMAT format = kind == 'F' ? D3DFMT_A32B32G32R32F : kind == 'f' ? D3DFMT_R32F : D3DFMT_X8R8G8B8;
	if (!make_room(out, format, width, height, floats ? D3DXIFF_PFM : D3DXIFF_PPM, pixels))
		return D3DXERR_INVALIDDATA;
	if (!pixels)
		return D3D_OK;
	++from.at;
	if (floats) {
		/* From the last row up; a negative scale says the lowest byte comes first. */
		const UINT count = kind == 'F' ? 3 : 1;
		if (from.at > from.end || (size_t)(from.end - from.at) < (size_t)width * height * count * 4)
			return D3DXERR_INVALIDDATA;
		for (UINT y = height; y--;)
			for (UINT x = 0; x < width; ++x) {
				float *const pixel = (float *)(out->made + (size_t)y * out->row_pitch) + (count == 3 ? 4 * x : x);
				for (UINT part = 0; part < count; ++part, from.at += 4) {
					const BYTE turned[4] = {from.at[3], from.at[2], from.at[1], from.at[0]};
					memcpy(pixel + part, scale[0] == '-' ? from.at : turned, 4);
				}
				if (count == 3)
					pixel[3] = 1;
			}
		return D3D_OK;
	}
	for (UINT y = 0; y < height; ++y)
		for (UINT x = 0; x < width; ++x) {
			BYTE *const pixel = out->made + (size_t)y * out->row_pitch + 4 * (size_t)x;
			for (int part = 2; part >= 0; --part) {
				UINT value;
				if (kind == '3') {
					if (!next_number(&from, &value))
						return D3DXERR_INVALIDDATA;
				} else {
					const UINT bytes = most > 255 ? 2 : 1;
					if ((size_t)(from.end - from.at) < bytes)
						return D3DXERR_INVALIDDATA;
					value = bytes == 2 ? from.at[0] << 8 | from.at[1] : from.at[0];
					from.at += bytes;
				}
				pixel[part] = (BYTE)(MIN(value, most) * 255 / most);
			}
			pixel[3] = 255;
		}
	return D3D_OK;
}

static BOOL radiance_row(reader *from, BYTE *row, UINT width)
{
	/* New rows say their length and hold each of the four parts in runs; the others hold whole pixels. */
	if (from->end - from->at >= 4 && width >= 8 && width < 32768 && from->at[0] == 2 && from->at[1] == 2 &&
		(UINT)(from->at[2] << 8 | from->at[3]) == width) {
		from->at += 4;
		for (UINT part = 0; part < 4; ++part)
			for (UINT x = 0; x < width;) {
				if (from->end - from->at < 2)
					return FALSE;
				UINT count = *from->at++;
				const BOOL same = count > 128;
				count -= same ? 128 : 0;
				if (!count || count > width - x || (size_t)(from->end - from->at) < (same ? 1 : count))
					return FALSE;
				for (UINT index = 0; index < count; ++index)
					row[4 * x++ + part] = from->at[same ? 0 : index];
				from->at += same ? 1 : count;
			}
		return TRUE;
	}
	UINT shift = 0;
	for (UINT x = 0; x < width;) {
		if (from->end - from->at < 4)
			return FALSE;
		const BYTE *const pixel = from->at;
		from->at += 4;
		if (x && pixel[0] == 1 && pixel[1] == 1 && pixel[2] == 1) {
			for (UINT count = (UINT)pixel[3] << shift; count && x < width; --count, ++x)
				memcpy(row + 4 * x, row + 4 * (x - 1), 4);
			shift = MIN(shift + 8, 24);
		} else {
			memcpy(row + 4 * x++, pixel, 4);
			shift = 0;
		}
	}
	return TRUE;
}

static HRESULT open_radiance(const BYTE *data, UINT size, BOOL pixels, image_file *out)
{
	reader from = {data, data + size};
	/* Lines until an empty one, then the size: "-Y height +X width". */
	for (UINT length = 1; length;) {
		length = 0;
		while (from.at < from.end && *from.at != '\n')
			++from.at, ++length;
		if (from.at++ >= from.end)
			return D3DXERR_INVALIDDATA;
	}
	char axis[4], other[4];
	UINT width, height;
	if (!next_word(&from, axis, sizeof axis) || !next_number(&from, &height) || !next_word(&from, other, sizeof other) || !next_number(&from, &width) ||
		axis[1] != 'Y' || other[0] != '+' || other[1] != 'X' || !make_room(out, D3DFMT_A32B32G32R32F, width, height, D3DXIFF_HDR, pixels))
		return D3DXERR_INVALIDDATA;
	if (!pixels)
		return D3D_OK;
	++from.at;
	BYTE *const row = ALLOC(4 * (size_t)width);
	if (!row)
		return E_OUTOFMEMORY;
	BOOL fine = TRUE;
	for (UINT y = 0; fine && y < height; ++y) {
		fine = radiance_row(&from, row, width);
		float *const pixel = (float *)(out->made + (size_t)(axis[0] == '-' ? y : height - 1 - y) * out->row_pitch);
		for (UINT x = 0; fine && x < width; ++x) {
			const BYTE *const shared = row + 4 * x;
			const float by = shared[3] ? (float)ldexp(1, shared[3] - 136) : 0;
			for (int part = 0; part < 3; ++part)
				pixel[4 * x + part] = shared[part] * by;
			pixel[4 * x + 3] = 1;
		}
	}
	FREE(row);
	return fine ? D3D_OK : D3DXERR_INVALIDDATA;
}

/* The system's codecs. */

static const struct {
	const GUID *id;
	D3DFORMAT format;
	UINT bits;
} coded[] = {
	{&GUID_WICPixelFormat8bppIndexed, D3DFMT_P8, 8},
	{&GUID_WICPixelFormat4bppIndexed, D3DFMT_P8, 4},
	{&GUID_WICPixelFormat2bppIndexed, D3DFMT_P8, 2},
	{&GUID_WICPixelFormat1bppIndexed, D3DFMT_P8, 1},
	{&GUID_WICPixelFormat8bppGray, D3DFMT_L8, 8},
	{&GUID_WICPixelFormat16bppGray, D3DFMT_L16, 16},
	{&GUID_WICPixelFormat16bppBGR555, D3DFMT_X1R5G5B5, 16},
	{&GUID_WICPixelFormat16bppBGR565, D3DFMT_R5G6B5, 16},
	{&GUID_WICPixelFormat24bppBGR, D3DFMT_R8G8B8, 24},
	{&GUID_WICPixelFormat32bppBGR, D3DFMT_X8R8G8B8, 32},
	{&GUID_WICPixelFormat32bppBGRA, D3DFMT_A8R8G8B8, 32},
	{&GUID_WICPixelFormat64bppRGBA, D3DFMT_A16B16G16R16, 64},
};

IWICImagingFactory *image_codecs(void)
{
	/* No thread needs COM for this library: the codecs' own function makes their factory. */
	typedef HRESULT (WINAPI *create)(UINT version, IWICImagingFactory **out);
	static IWICImagingFactory *kept;
	if (!kept) {
		const HMODULE library = LoadLibraryW(L"windowscodecs.dll");
		const create make = library ? (create)(void *)GetProcAddress(library, "WICCreateImagingFactory_Proxy") : NULL;
		IWICImagingFactory *made = NULL;
		if (!make || FAILED(make(WINCODEC_SDK_VERSION, &made)))
			return NULL;
		if (InterlockedCompareExchangePointer((void **)&kept, made, NULL))
			IWICImagingFactory_Release(made);
	}
	return kept;
}

static void take_palette(IWICImagingFactory *factory, IWICBitmapFrameDecode *frame, image_file *out)
{
	IWICPalette *palette = NULL;
	WICColor colors[256];
	UINT count = 0;
	if (SUCCEEDED(IWICImagingFactory_CreatePalette(factory, &palette)) && SUCCEEDED(IWICBitmapFrameDecode_CopyPalette(frame, palette)) &&
		SUCCEEDED(IWICPalette_GetColors(palette, 256, colors, &count)))
		for (UINT index = 0; index < count; ++index) {
			out->palette[index].peRed = (BYTE)(colors[index] >> 16);
			out->palette[index].peGreen = (BYTE)(colors[index] >> 8);
			out->palette[index].peBlue = (BYTE)colors[index];
			out->palette[index].peFlags = (BYTE)(colors[index] >> 24);
		}
	if (palette)
		IWICPalette_Release(palette);
	out->indexed = TRUE;
}

/* Rows of less than eight bits a pixel, spread out from their ends. */
static void spread_bits(image_file *out, UINT bits)
{
	for (UINT y = 0; bits < 8 && y < out->info.Height; ++y) {
		BYTE *const row = out->made + (size_t)y * out->row_pitch;
		for (UINT x = out->info.Width; x--;)
			row[x] = row[x * bits / 8] >> (8 - bits - x * bits % 8) & ((1 << bits) - 1);
	}
}

#ifndef DIRECT3D
/* The codecs never tell that a bitmap has transparent pixels: the library of Direct3D 9 finds them when any pixel has something in the byte
 * for it, those of Direct3D 10 and 11 never do. */
static BOOL has_alpha(IWICBitmapSource *source, UINT width, UINT height)
{
	const UINT pitch = width * 4;
	BYTE *const row = width <= 1 << 16 ? ALLOC(pitch) : NULL;
	BOOL found = FALSE;
	for (UINT y = 0; row && !found && y < height; ++y) {
		const WICRect line = {0, (INT)y, (INT)width, 1};
		if (FAILED(IWICBitmapSource_CopyPixels(source, &line, pitch, pitch, row)))
			break;
		for (UINT x = 3; !found && x < pitch; x += 4)
			found = row[x] != 0;
	}
	FREE(row);
	return found;
}
#endif

/* An image the system's codecs know. */
HRESULT open_coded(const BYTE *data, UINT size, BOOL pixels, D3DXIMAGE_FILEFORMAT kind, image_file *out)
{
	IWICImagingFactory *const factory = image_codecs();
	IWICStream *stream = NULL;
	IWICBitmapDecoder *decoder = NULL;
	IWICBitmapFrameDecode *frame = NULL;
	IWICBitmapSource *source = NULL;
	WICPixelFormatGUID format;
	UINT width, height, bits = 0;
	if (!factory)
		return E_FAIL;
	HRESULT result = IWICImagingFactory_CreateStream(factory, &stream);
	if (SUCCEEDED(result))
		result = IWICStream_InitializeFromMemory(stream, (BYTE *)data, size);
	if (SUCCEEDED(result))
		result = IWICImagingFactory_CreateDecoderFromStream(factory, (IStream *)stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder);
	if (SUCCEEDED(result))
		result = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
	if (SUCCEEDED(result))
		result = IWICBitmapFrameDecode_GetSize(frame, &width, &height);
	if (SUCCEEDED(result))
		result = IWICBitmapFrameDecode_GetPixelFormat(frame, &format);
	if (SUCCEEDED(result)) {
		D3DFORMAT made = D3DFMT_UNKNOWN;
		for (size_t index = 0; index < COUNT(coded); ++index)
			if (IsEqualGUID(&format, coded[index].id)) {
				made = coded[index].format;
				bits = coded[index].bits;
				result = IWICBitmapFrameDecode_QueryInterface(frame, &IID_IWICBitmapSource, (void **)&source);
			}
		/* Three bytes a pixel stay so in bitmaps alone. */
		if (SUCCEEDED(result) && made == D3DFMT_R8G8B8 && kind != D3DXIFF_BMP && kind != D3DXIFF_DIB) {
			IWICBitmapSource_Release(source);
			source = NULL;
			made = D3DFMT_X8R8G8B8;
			result = WICConvertBitmapSource(&GUID_WICPixelFormat32bppBGR, (IWICBitmapSource *)frame, &source);
		}
#ifndef DIRECT3D
		if (made == D3DFMT_X8R8G8B8 && kind == D3DXIFF_BMP && SUCCEEDED(result) && has_alpha(source, width, height))
			made = D3DFMT_A8R8G8B8;
#endif
		if (IsEqualGUID(&format, &GUID_WICPixelFormatBlackWhite) || IsEqualGUID(&format, &GUID_WICPixelFormat2bppGray) ||
			IsEqualGUID(&format, &GUID_WICPixelFormat4bppGray)) {
			made = D3DFMT_L8;
			bits = 8;
			result = WICConvertBitmapSource(&GUID_WICPixelFormat8bppGray, (IWICBitmapSource *)frame, &source);
		}
		if (made == D3DFMT_UNKNOWN) {
			/* The deep forms PNG has become sixteen bits a channel, everything else eight. */
			const BOOL deep = IsEqualGUID(&format, &GUID_WICPixelFormat48bppRGB) || IsEqualGUID(&format, &GUID_WICPixelFormat48bppBGR) ||
				IsEqualGUID(&format, &GUID_WICPixelFormat64bppBGRA);
			made = deep ? D3DFMT_A16B16G16R16 : D3DFMT_A8R8G8B8;
			bits = deep ? 64 : 32;
			result = WICConvertBitmapSource(deep ? &GUID_WICPixelFormat64bppRGBA : &GUID_WICPixelFormat32bppBGRA, (IWICBitmapSource *)frame, &source);
		}
		if (SUCCEEDED(result) && !make_room(out, made, width, height, kind, pixels))
			result = pixels ? E_OUTOFMEMORY : D3DXERR_INVALIDDATA;
		if (SUCCEEDED(result) && made == D3DFMT_P8)
			take_palette(factory, frame, out);
	}
	if (SUCCEEDED(result) && pixels) {
		/* Rows of few bits go in short rows of their own length first; the pitch has room for them. */
		result = IWICBitmapSource_CopyPixels(source, NULL, out->row_pitch, out->row_pitch * height, out->made);
		if (SUCCEEDED(result) && out->info.Format == D3DFMT_P8)
			spread_bits(out, bits);
	}
	if (source)
		IWICBitmapSource_Release(source);
	if (frame)
		IWICBitmapFrameDecode_Release(frame);
	if (decoder)
		IWICBitmapDecoder_Release(decoder);
	if (stream)
		IWICStream_Release(stream);
	return SUCCEEDED(result) || result == E_OUTOFMEMORY ? result : D3DXERR_INVALIDDATA;
}

/* A bitmap as resources hold it: without the header that says where the pixels start. */
static HRESULT open_bare_bitmap(const BYTE *data, UINT size, BOOL pixels, image_file *out)
{
	BITMAPINFOHEADER header;
	DWORD place, colors;
	memcpy(&place, data, sizeof place);
	if (place == sizeof(BITMAPCOREHEADER))
		colors = little(data + 10) <= 8 ? 3u << little(data + 10) : 0;
	else {
		if (size < sizeof header)
			return D3DXERR_INVALIDDATA;
		memcpy(&header, data, sizeof header);
		colors = header.biClrUsed ? header.biClrUsed : header.biBitCount <= 8 ? 1u << header.biBitCount : 0;
		colors = MIN(colors, 256) * 4 + (header.biCompression == BI_BITFIELDS && place == sizeof header ? 12 : 0);
	}
	BYTE *const whole = ALLOC((size_t)size + sizeof(BITMAPFILEHEADER));
	if (!whole)
		return E_OUTOFMEMORY;
	const DWORD length = size + sizeof(BITMAPFILEHEADER), start = sizeof(BITMAPFILEHEADER) + place + colors;
	memcpy(whole, "BM", 2);
	memcpy(whole + 2, &length, 4);
	memcpy(whole + 10, &start, 4);
	memcpy(whole + sizeof(BITMAPFILEHEADER), data, size);
	const HRESULT result = open_coded(whole, length, pixels, D3DXIFF_DIB, out);
	FREE(whole);
	return result;
}

HRESULT open_image(const void *data, UINT size, BOOL pixels, image_file *out)
{
	const BYTE *const bytes = data;
	HRESULT result;
	DWORD first;
	memset(out, 0, sizeof *out);
	if (!data || !size)
		return D3DERR_INVALIDCALL;
	if (size < 12)
		return D3DXERR_INVALIDDATA;
	memcpy(&first, bytes, sizeof first);
	if (first == FOURCC('D', 'D', 'S', ' '))
		result = open_dds(bytes, size, out);
	else if (first == FOURCC(0x89, 'P', 'N', 'G'))
		result = open_coded(bytes, size, pixels, D3DXIFF_PNG, out);
	else if ((first & 0xffffff) == 0xffd8ff)
		result = open_coded(bytes, size, pixels, D3DXIFF_JPG, out);
	else if ((first & 0xffff) == 0x4d42)
		result = open_coded(bytes, size, pixels, D3DXIFF_BMP, out);
	else if (!memcmp(bytes, "#?RADIANCE", 10) || !memcmp(bytes, "#?RGBE", 6))
		result = open_radiance(bytes, size, pixels, out);
	else if (bytes[0] == 'P' && (bytes[1] == '3' || bytes[1] == '6' || bytes[1] == 'F' || bytes[1] == 'f') && bytes[2] <= ' ')
		result = open_portable(bytes, size, pixels, out);
	else if (first == sizeof(BITMAPCOREHEADER) || first == sizeof(BITMAPINFOHEADER) || first == sizeof(BITMAPV4HEADER) || first == sizeof(BITMAPV5HEADER))
		result = open_bare_bitmap(bytes, size, pixels, out);
	else
		result = open_targa(bytes, size, pixels, out);
	if (FAILED(result))
		close_image(out);
	return result;
}

void close_image(image_file *file)
{
	FREE(file->made);
	file->made = NULL;
}

/* Files and resources. */

char *copy_text(const char *text)
{
	const size_t size = text ? strlen(text) + 1 : 0;
	char *const own = size ? ALLOC(size) : NULL;
	return own ? memcpy(own, text, size) : NULL;
}

WCHAR *wide_text(const char *text)
{
	const int length = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	WCHAR *const out = ALLOC(length * sizeof *out);
	if (out)
		MultiByteToWideChar(CP_ACP, 0, text, -1, out, length);
	return out;
}

HRESULT read_file(const WCHAR *path, void **data, DWORD *size)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	*data = NULL;
	*size = 0;
	if (file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	const DWORD length = GetFileSize(file, NULL);
	HRESULT result = S_OK;
	*data = ALLOC(length + 1);
	if (!*data)
		result = E_OUTOFMEMORY;
	else if (!ReadFile(file, *data, length, size, NULL) || *size != length)
		result = HRESULT_FROM_WIN32(GetLastError());
	CloseHandle(file);
	if (FAILED(result)) {
		FREE(*data);
		*data = NULL;
	}
	return result;
}

HRESULT write_file(const WCHAR *path, ID3DXBuffer *buffer)
{
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	DWORD written = 0;
	const BOOL fine = WriteFile(file, ID3DXBuffer_GetBufferPointer(buffer), ID3DXBuffer_GetBufferSize(buffer), &written, NULL);
	const HRESULT result = fine ? S_OK : HRESULT_FROM_WIN32(GetLastError());
	CloseHandle(file);
	return result;
}

/* A resource of the type given, or of the two an image may have. */
HRESULT find_resource(HMODULE module, const void *name, BOOL wide, const WCHAR *type, const void **data, DWORD *size)
{
	const WCHAR *const types[2] = {type ? type : (const WCHAR *)RT_RCDATA, type ? type : (const WCHAR *)RT_BITMAP};
	for (int index = 0; index < 2; ++index) {
		/* Types are numbers here, which both forms take alike. */
		const HRSRC found = wide ? FindResourceW(module, name, types[index]) : FindResourceA(module, name, (const char *)types[index]);
		const HGLOBAL loaded = found ? LoadResource(module, found) : NULL;
		if (loaded) {
			*data = LockResource(loaded);
			*size = SizeofResource(module, found);
			return S_OK;
		}
	}
	return D3DXERR_INVALIDDATA;
}

HRESULT WINAPI D3DXGetImageInfoFromFileInMemory(const void *data, UINT size, D3DXIMAGE_INFO *info)
{
	image_file file;
	const HRESULT result = open_image(data, size, FALSE, &file);
	if (SUCCEEDED(result) && info)
		*info = file.info;
	close_image(&file);
	return result;
}
