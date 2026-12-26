/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Pixels of every format read and written as four floats, and images brought to another format or size. Images are taken a row at a time,
 * so a large one needs room for a few rows only. */
#include "d3dx.h"

#define PLAIN(id, bytes, a, r, g, b, as, rs, gs, bs) {id, PIXEL_PLAIN, bytes, {a, r, g, b}, {as, rs, gs, bs}, 0}
static const pixel_format formats[] = {
	PLAIN(D3DFMT_A8R8G8B8, 4, 8, 8, 8, 8, 24, 16, 8, 0),
	PLAIN(D3DFMT_X8R8G8B8, 4, 0, 8, 8, 8, 0, 16, 8, 0),
	PLAIN(D3DFMT_A8B8G8R8, 4, 8, 8, 8, 8, 24, 0, 8, 16),
	PLAIN(D3DFMT_X8B8G8R8, 4, 0, 8, 8, 8, 0, 0, 8, 16),
	PLAIN(D3DFMT_R8G8B8, 3, 0, 8, 8, 8, 0, 16, 8, 0),
	PLAIN(D3DFMT_R5G6B5, 2, 0, 5, 6, 5, 0, 11, 5, 0),
	PLAIN(D3DFMT_X1R5G5B5, 2, 0, 5, 5, 5, 0, 10, 5, 0),
	PLAIN(D3DFMT_A1R5G5B5, 2, 1, 5, 5, 5, 15, 10, 5, 0),
	PLAIN(D3DFMT_A4R4G4B4, 2, 4, 4, 4, 4, 12, 8, 4, 0),
	PLAIN(D3DFMT_X4R4G4B4, 2, 0, 4, 4, 4, 0, 8, 4, 0),
	PLAIN(D3DFMT_R3G3B2, 1, 0, 3, 3, 2, 0, 5, 2, 0),
	PLAIN(D3DFMT_A8R3G3B2, 2, 8, 3, 3, 2, 8, 5, 2, 0),
	PLAIN(D3DFMT_A2R10G10B10, 4, 2, 10, 10, 10, 30, 20, 10, 0),
	PLAIN(D3DFMT_A2B10G10R10, 4, 2, 10, 10, 10, 30, 0, 10, 20),
	PLAIN(D3DFMT_A16B16G16R16, 8, 16, 16, 16, 16, 48, 0, 16, 32),
	PLAIN(D3DFMT_G16R16, 4, 0, 16, 16, 0, 0, 0, 16, 0),
	PLAIN(D3DFMT_A8, 1, 8, 0, 0, 0, 0, 0, 0, 0),
	{D3DFMT_L8, PIXEL_GRAY, 1, {0, 8}, {0, 0}, 0},
	{D3DFMT_L16, PIXEL_GRAY, 2, {0, 16}, {0, 0}, 0},
	{D3DFMT_A8L8, PIXEL_GRAY, 2, {8, 8}, {8, 0}, 0},
	{D3DFMT_A4L4, PIXEL_GRAY, 1, {4, 4}, {4, 0}, 0},
	{D3DFMT_P8, PIXEL_INDEXED, 1, {0}, {0}, 0},
	{D3DFMT_A8P8, PIXEL_INDEXED, 2, {8}, {8}, 0},
	/* Signed channels lie from the lowest bits up; the ones that hold lightness beside them take no sign. */
	{D3DFMT_V8U8, PIXEL_PLAIN, 2, {0, 8, 8, 0}, {0, 0, 8, 0}, 15},
	{D3DFMT_Q8W8V8U8, PIXEL_PLAIN, 4, {8, 8, 8, 8}, {24, 0, 8, 16}, 15},
	{D3DFMT_V16U16, PIXEL_PLAIN, 4, {0, 16, 16, 0}, {0, 0, 16, 0}, 15},
	{D3DFMT_Q16W16V16U16, PIXEL_PLAIN, 8, {16, 16, 16, 16}, {48, 0, 16, 32}, 15},
	{D3DFMT_A2W10V10U10, PIXEL_PLAIN, 4, {2, 10, 10, 10}, {30, 0, 10, 20}, 14},
	{D3DFMT_L6V5U5, PIXEL_PLAIN, 2, {0, 5, 5, 6}, {0, 0, 5, 10}, 6},
	{D3DFMT_X8L8V8U8, PIXEL_PLAIN, 4, {0, 8, 8, 8}, {0, 0, 8, 16}, 6},
	{D3DFMT_R16F, PIXEL_HALF, 2, {0, 16, 0, 0}, {0}, 0},
	{D3DFMT_G16R16F, PIXEL_HALF, 4, {0, 16, 16, 0}, {0}, 0},
	{D3DFMT_A16B16G16R16F, PIXEL_HALF, 8, {16, 16, 16, 16}, {0}, 0},
	{D3DFMT_R32F, PIXEL_FLOAT, 4, {0, 32, 0, 0}, {0}, 0},
	{D3DFMT_G32R32F, PIXEL_FLOAT, 8, {0, 32, 32, 0}, {0}, 0},
	{D3DFMT_A32B32G32R32F, PIXEL_FLOAT, 16, {32, 32, 32, 32}, {0}, 0},
	{D3DFMT_YUY2, PIXEL_PAIR, 4, {0}, {0}, 0},
	{D3DFMT_UYVY, PIXEL_PAIR, 4, {0}, {0}, 0},
	{D3DFMT_R8G8_B8G8, PIXEL_PAIR, 4, {0}, {0}, 0},
	{D3DFMT_G8R8_G8B8, PIXEL_PAIR, 4, {0}, {0}, 0},
	{D3DFMT_DXT1, PIXEL_BLOCK, 8, {0}, {0}, 0},
	{D3DFMT_DXT2, PIXEL_BLOCK, 16, {0}, {0}, 0},
	{D3DFMT_DXT3, PIXEL_BLOCK, 16, {0}, {0}, 0},
	{D3DFMT_DXT4, PIXEL_BLOCK, 16, {0}, {0}, 0},
	{D3DFMT_DXT5, PIXEL_BLOCK, 16, {0}, {0}, 0},
	/* The one kind of depth programs reach themselves takes the first channel. */
	PLAIN(D3DFMT_D16_LOCKABLE, 2, 0, 16, 0, 0, 0, 0, 0, 0),
	/* Other depth is copied as it is, never brought to another format. */
	{D3DFMT_D16, PIXEL_OPAQUE, 2, {0}, {0}, 0},
	{D3DFMT_D32, PIXEL_OPAQUE, 4, {0}, {0}, 0},
	{D3DFMT_D24S8, PIXEL_OPAQUE, 4, {0}, {0}, 0},
	{D3DFMT_D24X8, PIXEL_OPAQUE, 4, {0}, {0}, 0},
	{D3DFMT_D32F_LOCKABLE, PIXEL_OPAQUE, 4, {0}, {0}, 0},
};

const pixel_format *format_of(D3DFORMAT id)
{
	for (size_t index = 0; index < COUNT(formats); ++index)
		if (formats[index].id == id)
			return &formats[index];
	return NULL;
}

UINT row_bytes(const pixel_format *format, UINT width)
{
	const UINT across = format->kind == PIXEL_BLOCK ? 4 : format->kind == PIXEL_PAIR ? 2 : 1;
	return (width + across - 1) / across * format->bytes;
}

UINT row_count(const pixel_format *format, UINT height)
{
	return format->kind == PIXEL_BLOCK ? (height + 3) / 4 : height;
}

static float limited(float value, float low, float high)
{
	/* What is no number becomes the lowest one. */
	return value > low ? MIN(value, high) : low;
}

static UINT64 bytes_at(const BYTE *at, UINT count)
{
	UINT64 value = 0;
	for (UINT byte = 0; byte < count; ++byte)
		value |= (UINT64)at[byte] << (8 * byte);
	return value;
}

static void put_bytes(BYTE *at, UINT count, UINT64 value)
{
	for (UINT byte = 0; byte < count; ++byte)
		at[byte] = (BYTE)(value >> (8 * byte));
}

/* The whole number nearest to a value. Between two, the libraries of Direct3D 10 and 11 take the even one and that of Direct3D 9 the next. */
static double nearest(double value)
{
#ifdef DIRECT3D
	const double low = floor(value), rest = value - low;
	return rest > 0.5 || (rest == 0.5 && fmod(low, 2) != 0) ? low + 1 : low;
#else
	const float raised = (float)value + 0.5f;
	return floor(raised);
#endif
}

static float channel_from(UINT64 pixel, UINT bits, UINT shift, BOOL is_signed)
{
	const UINT value = (UINT)(pixel >> shift) & ((1u << bits) - 1);
	if (!is_signed)
#ifdef DIRECT3D
		return (float)value * (1.0f / ((1u << bits) - 1));
#else
		return (float)value / ((1u << bits) - 1);
#endif
	const int whole = (int)(value << (32 - bits)) >> (32 - bits);
	return MAX((float)whole / ((1 << (bits - 1)) - 1), -1.0f);
}

/* A part of a format's range as a number of its steps, as exact as the parts are and no more. */
static float level_of(float value, UINT most)
{
	return value * (float)most;
}

static UINT64 channel_to(float value, UINT bits, UINT shift, BOOL is_signed, float dither)
{
	UINT made;
	if (is_signed)
		made = (UINT)(int)nearest(limited(value, -1, 1) * ((1 << (bits - 1)) - 1)) & ((1u << bits) - 1);
	else {
		const UINT most = (1u << bits) - 1;
		made = (UINT)limited((float)nearest(level_of(limited(value, 0, 1), most) + dither), 0, (float)most);
	}
	return (UINT64)made << shift;
}

static float gray_of(const D3DXVECTOR4 *color)
{
	return 0.2125f * color->x + 0.7154f * color->y + 0.0721f * color->z;
}

/* Brightness and two differences of video, on their studio ranges. */
static void from_video(float y, float u, float v, D3DXVECTOR4 *out)
{
	const float bright = 1.164384f * (y - 16 / 255.0f), blue = u - 128 / 255.0f, red = v - 128 / 255.0f;
	out->x = limited(bright + 1.596027f * red, 0, 1);
	out->y = limited(bright - 0.391762f * blue - 0.812968f * red, 0, 1);
	out->z = limited(bright + 2.017232f * blue, 0, 1);
	out->w = 1;
}

/* Where a pair's four bytes lie: both first values, then the two the pixels share. */
static const BYTE *pair_places(D3DFORMAT id)
{
	static const BYTE first[4] = {0, 2, 1, 3}, second[4] = {1, 3, 0, 2};
	return id == D3DFMT_YUY2 || id == D3DFMT_G8R8_G8B8 ? first : second;
}

/* Floats of a few bits: five for the power of two, the others after the point, and no sign. */
static float small_float(UINT value, UINT after)
{
	const UINT power = value >> after, rest = value & ((1u << after) - 1);
	return power ? (float)ldexp(1 + (double)rest / (1u << after), (int)power - 15) : (float)ldexp((double)rest / (1u << after), -14);
}

static void from_packed(const pixel_format *format, UINT value, D3DXVECTOR4 *out)
{
	if (format->kind == PIXEL_SMALL_FLOATS) {
		out->x = small_float(value & 0x7ff, 6);
		out->y = small_float(value >> 11 & 0x7ff, 6);
		out->z = small_float(value >> 22, 5);
	} else {
		const double unit = ldexp(1, (int)(value >> 27) - 24);
		out->x = (float)((value & 0x1ff) * unit);
		out->y = (float)((value >> 9 & 0x1ff) * unit);
		out->z = (float)((value >> 18 & 0x1ff) * unit);
	}
	out->w = 1;
}

/* Whole numbers of up to 32 bits a channel. */
static void read_whole(const pixel_format *format, const BYTE *at, float channels[4])
{
	for (int channel = 0; channel < 4; ++channel) {
		const UINT bits = format->bits[channel], shift = format->shifts[channel];
		if (!bits)
			continue;
		const UINT value = (UINT)(bytes_at(at + shift / 8, (shift % 8 + bits + 7) / 8) >> (shift % 8) & ((1ull << bits) - 1));
		channels[channel] = format->is_signed ? (float)((int)(value << (32 - bits)) >> (32 - bits)) : (float)value;
	}
}

/* A row of the picture's box as colors. */
void read_pixels(const picture *from, UINT y, UINT z, D3DXVECTOR4 *out)
{
	const pixel_format *const format = from->format;
	const BYTE *const slice = from->bits + (size_t)(from->z + z) * from->slice_pitch;
	if (format->kind == PIXEL_BLOCK) {
		const UINT line = from->y + y;
		const BYTE *const row = slice + (size_t)(line / 4) * from->row_pitch;
		for (UINT x = 0; x < from->width;) {
			D3DXVECTOR4 four[4];
			const UINT place = from->x + x;
			decode_block_row(format->id, row + (size_t)(place / 4) * format->bytes, line % 4, four);
			for (UINT inside = place % 4; inside < 4 && x < from->width; ++inside, ++x)
				out[x] = four[inside];
		}
		return;
	}
	const BYTE *const row = slice + (size_t)(from->y + y) * from->row_pitch;
	if (format->kind == PIXEL_PAIR) {
		const BYTE *const places = pair_places(format->id);
		for (UINT x = 0; x < from->width; ++x) {
			const UINT place = from->x + x;
			const BYTE *const pair = row + (size_t)(place / 2) * 4;
			const float own = pair[places[place % 2]] / 255.0f, one = pair[places[2]] / 255.0f, other = pair[places[3]] / 255.0f;
			if (format->id == D3DFMT_YUY2 || format->id == D3DFMT_UYVY)
				from_video(own, one, other, out + x);
			else {
				const D3DXVECTOR4 color = {one, own, other, 1};
				out[x] = color;
			}
		}
		return;
	}
	const BYTE *at = row + (size_t)from->x * format->bytes;
	for (UINT x = 0; x < from->width; ++x, at += format->bytes) {
		float channels[4] = {1, 1, 1, 1};
		if (format->kind == PIXEL_FLOAT || format->kind == PIXEL_HALF) {
			/* Red first, alpha last. */
			const UINT count = format->bytes / (format->kind == PIXEL_FLOAT ? 4 : 2);
			const float rest = format->empty ? 0 : 1;
			float values[4] = {rest, rest, rest, 1};
			if (format->kind == PIXEL_FLOAT)
				memcpy(values, at, count * 4);
			else {
				D3DXFLOAT16 halves[4];
				memcpy(halves, at, count * 2);
				D3DXFloat16To32Array(values, halves, count);
			}
			memcpy(out + x, values, sizeof values);
			continue;
		}
		if (format->kind == PIXEL_SMALL_FLOATS || format->kind == PIXEL_SHARED) {
			from_packed(format, (UINT)bytes_at(at, 4), out + x);
			continue;
		}
		if (format->empty)
			channels[1] = channels[2] = channels[3] = 0;
		const UINT64 pixel = format->kind == PIXEL_INTEGER ? 0 : bytes_at(at, format->bytes);
		if (format->kind == PIXEL_INTEGER)
			read_whole(format, at, channels);
		else if (format->kind == PIXEL_INDEXED) {
			const PALETTEENTRY *const entry = from->palette ? from->palette + (pixel & 255) : NULL;
			if (entry) {
				channels[1] = entry->peRed / 255.0f;
				channels[2] = entry->peGreen / 255.0f;
				channels[3] = entry->peBlue / 255.0f;
				channels[0] = entry->peFlags / 255.0f;
			}
			if (format->bits[0])
				channels[0] = channel_from(pixel, 8, 8, FALSE);
		} else {
			for (int channel = 0; channel < 4; ++channel)
				if (format->bits[channel])
					channels[channel] = channel_from(pixel, format->bits[channel], format->shifts[channel], format->is_signed >> channel & 1);
			if (format->kind == PIXEL_GRAY)
				channels[2] = channels[3] = channels[1];
			else if (format->id == D3DFMT_A8)
				channels[1] = channels[2] = channels[3] = 0;
		}
		out[x].x = channels[1];
		out[x].y = channels[2];
		out[x].z = channels[3];
		out[x].w = channels[0];
	}
}

static UINT to_small_float(float value, UINT after)
{
	const UINT most = (30u << after) | ((1u << after) - 1);
	int power;
	if (!(value > 0))
		return 0;
	const double half = frexp(value, &power);
	if (power < -13)
		return (UINT)(ldexp(value, 14 + after));
	const UINT made = (UINT)((power + 14) << after) + (UINT)((half * 2 - 1) * (1u << after));
	return power > 16 ? most : MIN(made, most);
}

static UINT to_packed(const pixel_format *format, const D3DXVECTOR4 *in)
{
	if (format->kind == PIXEL_SMALL_FLOATS)
		return to_small_float(in->x, 6) | to_small_float(in->y, 6) << 11 | to_small_float(in->z, 5) << 22;
	/* Three colors share the power of two of the largest. */
	const float r = limited(in->x, 0, 65408), g = limited(in->y, 0, 65408), b = limited(in->z, 0, 65408), most = MAX(MAX(r, g), b);
	int power = -15;
	if (most > 0)
		frexp(most, &power);
	power = MAX(power, -15);
	const double unit = ldexp(1, 9 - power);
	return (UINT)(r * unit) | (UINT)(g * unit) << 9 | (UINT)(b * unit) << 18 | (UINT)(power + 15) << 27;
}

static void write_whole(const pixel_format *format, BYTE *at, const float channels[4])
{
	memset(at, 0, format->bytes);
	for (int channel = 0; channel < 4; ++channel) {
		const UINT bits = format->bits[channel], shift = format->shifts[channel];
		if (!bits)
			continue;
		const double most = (double)((1ull << (bits - !!format->is_signed)) - 1), least = format->is_signed ? -most - 1 : 0;
		const double value = channels[channel] > least ? MIN((double)channels[channel], most) : least;
		const UINT64 kept = ((UINT64)(INT64)nearest(value) & ((1ull << bits) - 1)) << (shift % 8);
		for (UINT byte = 0; byte < (shift % 8 + bits + 7) / 8; ++byte)
			at[shift / 8 + byte] |= (BYTE)(kept >> (8 * byte));
	}
}

static UINT nearest_entry(const PALETTEENTRY *palette, const D3DXVECTOR4 *color)
{
	UINT best = 0;
	float least = 1e30f;
	for (UINT index = 0; palette && index < 256; ++index) {
		const float r = palette[index].peRed / 255.0f - color->x, g = palette[index].peGreen / 255.0f - color->y;
		const float b = palette[index].peBlue / 255.0f - color->z, a = palette[index].peFlags / 255.0f - color->w;
		const float gap = r * r + g * g + b * b + a * a;
		if (gap < least) {
			least = gap;
			best = index;
		}
	}
	return best;
}

static void write_pair(D3DFORMAT id, BYTE *pair, const D3DXVECTOR4 *first, const D3DXVECTOR4 *second)
{
	const BYTE *const places = pair_places(id);
	float own[2], shared[2];
	if (id == D3DFMT_YUY2 || id == D3DFMT_UYVY) {
		const D3DXVECTOR4 *const both[2] = {first, second};
		shared[0] = shared[1] = 128 / 255.0f;
		for (int pixel = 0; pixel < 2; ++pixel) {
			const float r = limited(both[pixel]->x, 0, 1), g = limited(both[pixel]->y, 0, 1), b = limited(both[pixel]->z, 0, 1);
			own[pixel] = 16 / 255.0f + 0.256788f * r + 0.504129f * g + 0.097906f * b;
			shared[0] += (-0.148223f * r - 0.290993f * g + 0.439216f * b) / 2;
			shared[1] += (0.439216f * r - 0.367788f * g - 0.071427f * b) / 2;
		}
	} else {
		own[0] = first->y;
		own[1] = second->y;
		shared[0] = (first->x + second->x) / 2;
		shared[1] = (first->z + second->z) / 2;
	}
	for (int part = 0; part < 2; ++part) {
		pair[places[part]] = (BYTE)(limited(own[part], 0, 1) * 255 + 0.5f);
		pair[places[2 + part]] = (BYTE)(limited(shared[part], 0, 1) * 255 + 0.5f);
	}
}

/* An even pattern of small steps that keeps the mean of what a format of few bits cannot hold. */
static float dither_at(UINT x, UINT y)
{
	/* The sixteenth of a step around which each place takes the next one, as Windows' library has them. */
	static const BYTE from[4][4] = {{1, 9, 3, 11}, {7, 15, 5, 13}, {4, 12, 2, 10}, {6, 14, 8, 16}};
	return (8.5f - from[y & 3][x & 3]) / 16;
}

/* Puts rows into the picture's box. Blocks are made once their four rows are there: room holds them. */
static void write_pixels(const picture *to, UINT y, UINT z, const D3DXVECTOR4 *in, BOOL dither, BOOL half, D3DXVECTOR4 *room)
{
	const pixel_format *const format = to->format;
	BYTE *const slice = to->bits + (size_t)(to->z + z) * to->slice_pitch;
	if (format->kind == PIXEL_BLOCK) {
		const UINT line = to->y + y, first = to->x / 4, last = (to->x + to->width + 3) / 4, stride = (last - first) * 4;
		BYTE *const row = slice + (size_t)(line / 4) * to->row_pitch;
		const BOOL starts = !y || !(line % 4), partial = to->x % 4 || to->width % 4 || to->y % 4 || to->height % 4;
		if (starts && partial)
			for (UINT block = first; block < last; ++block)
				for (UINT inside = 0; inside < 4; ++inside)
					decode_block_row(format->id, row + (size_t)block * format->bytes, inside, room + inside * stride + (block - first) * 4);
		memcpy(room + (line % 4) * stride + to->x % 4, in, to->width * sizeof *in);
		if (line % 4 != 3 && y + 1 != to->height)
			return;
		for (UINT block = first; block < last; ++block) {
			D3DXVECTOR4 pixels[16];
			for (UINT inside = 0; inside < 4; ++inside)
				memcpy(pixels + 4 * inside, room + inside * stride + (block - first) * 4, 4 * sizeof *pixels);
			encode_block(format->id, pixels, row + (size_t)block * format->bytes);
		}
		return;
	}
	BYTE *const row = slice + (size_t)(to->y + y) * to->row_pitch;
	if (format->kind == PIXEL_PAIR) {
		for (UINT x = 0; x < to->width; x += 2)
			write_pair(format->id, row + (size_t)((to->x + x) / 2) * 4, in + x, in + MIN(x + 1, to->width - 1));
		return;
	}
	BYTE *at = row + (size_t)to->x * format->bytes;
	for (UINT x = 0; x < to->width; ++x, at += format->bytes) {
		if (format->kind == PIXEL_FLOAT) {
			memcpy(at, in + x, format->bytes);
			continue;
		}
		if (format->kind == PIXEL_HALF) {
			D3DXFLOAT16 halves[4];
			D3DXFloat32To16Array(halves, (const float *)(in + x), format->bytes / 2);
			memcpy(at, halves, format->bytes);
			continue;
		}
		if (format->kind == PIXEL_SMALL_FLOATS || format->kind == PIXEL_SHARED) {
			put_bytes(at, 4, to_packed(format, in + x));
			continue;
		}
		if (format->kind == PIXEL_INTEGER) {
			const float whole[4] = {in[x].w, in[x].x, in[x].y, in[x].z};
			write_whole(format, at, whole);
			continue;
		}
		/* The mean of four pixels lies on quarters of a step: what falls between two steps is raised whatever the parts lost on their way. */
#ifdef DIRECT3D
		const float noise = dither ? dither_at(x, y) : 0;
		(void)half;
#else
		const float noise = dither ? dither_at(x, y) : half ? 1.0f / 1024 : 0;
#endif
		UINT64 pixel = 0;
		if (format->kind == PIXEL_INDEXED) {
			pixel = nearest_entry(to->palette, in + x);
			if (format->bits[0])
				pixel |= channel_to(in[x].w, 8, 8, FALSE, noise);
		} else {
			const float channels[4] = {in[x].w, format->kind == PIXEL_GRAY ? gray_of(in + x) : in[x].x, in[x].y, in[x].z};
			for (int channel = 0; channel < 4; ++channel)
				if (format->bits[channel])
					pixel |= channel_to(channels[channel], format->bits[channel], format->shifts[channel], format->is_signed >> channel & 1, noise);
		}
		put_bytes(at, format->bytes, pixel);
	}
}

/* What each place along one side takes from the source: a run of its pixels with their weights. */
typedef struct {
	int first;
	UINT count;
	float *weights;
} share;

typedef struct {
	share *shares;
	UINT most;
	float *weights;
} side;

/* How much of a pixel that fades into its neighbours lies before a place counted from its middle. */
static float pixel_before(float place)
{
	if (place <= -1 || place >= 1)
		return place > 0;
	return place < 0 ? (1 + place) * (1 + place) / 2 : 1 - (1 - place) * (1 - place) / 2;
}

/* An image cut in half on every side takes two pixels for one, and leaves out what is odd. Any other box is an area of the image between whose pixels
 * the colours run evenly, and so is what is called a triangle, whatever the sizes. */
static BOOL halves(UINT to, UINT from)
{
	return to == MAX(from / 2, 1);
}

static BOOL make_side(side *out, UINT to, UINT from, UINT filter, BOOL half)
{
	const float scale = half ? (from > 1 ? 2 : 1) : (float)from / to;
	const BOOL same = to == from && (filter == D3DX_FILTER_POINT || filter == D3DX_FILTER_LINEAR || half);
	const BOOL area = !half && (filter == D3DX_FILTER_TRIANGLE || filter == D3DX_FILTER_BOX);
	const float reach = half ? scale / 2 : area ? scale / 2 + 1 : 1;
	out->most = same ? 1 : (UINT)ceil(2 * reach) + 1;
	out->shares = ALLOC(to * sizeof *out->shares);
	out->weights = ALLOC((size_t)to * out->most * sizeof *out->weights);
	if (!out->shares || !out->weights)
		return FALSE;
	for (UINT place = 0; place < to; ++place) {
		share *const own = &out->shares[place];
		const float middle = (place + 0.5f) * scale;
		own->weights = out->weights + (size_t)place * out->most;
		if (same) {
			own->first = (int)place;
			own->count = 1;
			own->weights[0] = 1;
			continue;
		}
		own->first = (int)floor(middle - reach + (half ? 0 : 0.5));
		float whole = 0;
		for (UINT index = 0; index < out->most; ++index) {
			const float low = (float)own->first + index, away = low + 0.5f - middle;
			float weight;
			if (half)
				weight = low + 1 <= middle + reach;
			else if (area)
				weight = pixel_before(away + scale / 2) - pixel_before(away - scale / 2);
			else
				weight = 1 - (away < 0 ? -away : away) / reach;
			own->weights[index] = MAX(weight, 0.0f);
			whole += own->weights[index];
			if (own->weights[index] > 0)
				own->count = index + 1;
		}
		for (UINT index = 0; index < own->count; ++index)
			own->weights[index] /= whole;
	}
	return TRUE;
}

static void free_side(side *part)
{
	FREE(part->shares);
	FREE(part->weights);
}

/* Beyond an edge the image comes again, or its mirror. */
static UINT inside(int place, UINT size, BOOL mirror)
{
	const int whole = mirror ? 2 * (int)size : (int)size;
	int at = place % whole;
	if (at < 0)
		at += whole;
	return at < (int)size ? (UINT)at : (UINT)(whole - 1 - at);
}

/* The curve of screens. The libraries of Direct3D 10 and 11 take squares and roots where colors come back to it, and a power of 2.2 on the way out
 * or in alone. */
static float to_linear(float value, BOOL back)
{
#ifdef DIRECT3D
	return back ? value * value : (float)pow(value, 2.2);
#else
	(void)back;
	return value <= 0.04045f ? value / 12.92f : (float)pow((value + 0.055) / 1.055, 2.4);
#endif
}

static float from_linear(float value, BOOL back)
{
#ifdef DIRECT3D
	return back ? (float)sqrt(value) : (float)pow(value, 1 / 2.2);
#else
	(void)back;
	return value <= 0.0031308f ? value * 12.92f : (float)(1.055 * pow(value, 1 / 2.4) - 0.055);
#endif
}

static D3DCOLOR color_of(const D3DXVECTOR4 *color)
{
	return (D3DCOLOR)(channel_to(color->w, 8, 24, FALSE, 0) | channel_to(color->x, 8, 16, FALSE, 0) | channel_to(color->y, 8, 8, FALSE, 0) |
		channel_to(color->z, 8, 0, FALSE, 0));
}

typedef struct {
	const picture *from;
	DWORD filter;
	D3DCOLOR key;
} row_source;

static void read_row(const row_source *source, UINT y, UINT z, D3DXVECTOR4 *out)
{
	const BOOL back = (source->filter & D3DX_FILTER_SRGB) == D3DX_FILTER_SRGB;
	read_pixels(source->from, y, z, out);
	for (UINT x = 0; source->key && x < source->from->width; ++x)
		if (color_of(out + x) == source->key)
			memset(out + x, 0, sizeof *out);
	if (source->filter & D3DX_FILTER_SRGB_IN)
		for (UINT x = 0; x < source->from->width; ++x) {
			out[x].x = to_linear(out[x].x, back);
			out[x].y = to_linear(out[x].y, back);
			out[x].z = to_linear(out[x].z, back);
		}
}

/* Rows brought to the destination's width already, kept while the rows that need them are made. */
typedef struct {
	D3DXVECTOR4 *rows;
	UINT *keys, room, next, width;
	D3DXVECTOR4 *whole;
} row_store;

static const D3DXVECTOR4 *stored_row(row_store *store, const row_source *source, const side *across, UINT y, UINT z)
{
	const UINT key = z * source->from->height + y + 1;
	for (UINT index = 0; index < store->room; ++index)
		if (store->keys[index] == key)
			return store->rows + (size_t)index * store->width;
	const UINT place = store->next;
	store->next = (store->next + 1) % store->room;
	store->keys[place] = key;
	D3DXVECTOR4 *const out = store->rows + (size_t)place * store->width;
	read_row(source, y, z, store->whole);
	const BOOL mirror = (source->filter & D3DX_FILTER_MIRROR_U) != 0;
	for (UINT x = 0; x < store->width; ++x) {
		const share *const own = &across->shares[x];
		D3DXVECTOR4 sum = {0, 0, 0, 0};
		for (UINT index = 0; index < own->count; ++index) {
			const D3DXVECTOR4 *const pixel = store->whole + inside(own->first + (int)index, source->from->width, mirror);
			const float weight = own->weights[index];
			sum.x += pixel->x * weight;
			sum.y += pixel->y * weight;
			sum.z += pixel->z * weight;
			sum.w += pixel->w * weight;
		}
		out[x] = sum;
	}
	return out;
}

/* Whether a format holds numbers as they are, rather than parts of a whole. */
static BOOL holds_numbers(const pixel_format *format)
{
	return format->kind == PIXEL_FLOAT || format->kind == PIXEL_HALF || format->kind >= PIXEL_INTEGER;
}

/* Signed and unsigned channels stand for each other over their whole ranges. */
static void change_range(D3DXVECTOR4 *row, UINT width, const pixel_format *from, const pixel_format *to)
{
	if (holds_numbers(from) || holds_numbers(to))
		return;
	for (int channel = 0; channel < 4; ++channel) {
		const BOOL has = to->is_signed >> channel & 1;
#ifdef DIRECT3D
		/* A channel that a signed format lacks lies in the middle too. */
		const BOOL had = from->is_signed != 0, skipped = FALSE;
#else
		const BOOL had = from->is_signed >> channel & 1, skipped = had && !from->bits[channel];
#endif
		if (had == has || skipped)
			continue;
		float *const values = (float *)row + (channel + 3) % 4;
		for (UINT x = 0; x < width; ++x)
			values[4 * x] = has ? values[4 * x] * 2 - 1 : (values[4 * x] + 1) / 2;
	}
}

static BOOL aligned(const picture *image)
{
	const UINT unit = image->format->kind == PIXEL_BLOCK ? 4 : 1, across = image->format->kind == PIXEL_PAIR ? 2 : unit;
	return !(image->x % across) && !(image->y % unit) && (!(image->width % across) || image->x + image->width == image->whole_width) &&
		(!(image->height % unit) || image->y + image->height == image->whole_height);
}

static void copy_bits(const picture *to, const picture *from)
{
	const pixel_format *const format = to->format;
	const UINT bytes = row_bytes(format, to->width), rows = row_count(format, to->height), unit = format->kind == PIXEL_BLOCK ? 4 : 1;
	for (UINT z = 0; z < to->depth; ++z)
		for (UINT row = 0; row < rows; ++row)
			memcpy(to->bits + (size_t)(to->z + z) * to->slice_pitch + (size_t)(to->y / unit + row) * to->row_pitch + row_bytes(format, to->x),
				from->bits + (size_t)(from->z + z) * from->slice_pitch + (size_t)(from->y / unit + row) * from->row_pitch + row_bytes(format, from->x),
				bytes);
}

HRESULT copy_picture(const picture *to, const picture *from, DWORD filter, D3DCOLOR key)
{
	const UINT way = filter & 0xff;
	if (way < D3DX_FILTER_NONE || way > D3DX_FILTER_BOX)
		return D3DERR_INVALIDCALL;
	if (!to->width || !to->height || !to->depth || !from->width || !from->height || !from->depth)
		return D3D_OK;
	const BOOL same_size = to->width == from->width && to->height == from->height && to->depth == from->depth;
	const BOOL same_format = to->format == from->format && (to->format->kind != PIXEL_INDEXED || !to->palette || !from->palette ||
		!memcmp(to->palette, from->palette, 256 * sizeof *to->palette));
	const DWORD srgb = filter & D3DX_FILTER_SRGB;
	const BOOL back = srgb == D3DX_FILTER_SRGB;
	if (same_size && same_format && !key && (!srgb || srgb == D3DX_FILTER_SRGB) && aligned(to) && aligned(from)) {
		copy_bits(to, from);
		return D3D_OK;
	}
	if (to->format->kind == PIXEL_OPAQUE || from->format->kind == PIXEL_OPAQUE)
		return E_NOTIMPL;
	const BOOL filtered = way > D3DX_FILTER_POINT && !same_size, dither = (filter & (D3DX_FILTER_DITHER | D3DX_FILTER_DITHER_DIFFUSION)) != 0;
	const BOOL half = filtered && way == D3DX_FILTER_BOX && halves(to->width, from->width) && halves(to->height, from->height) && halves(to->depth, from->depth);
#if !defined(_WIN64) && !defined(DIRECT3D)
	/* The 32-bit library takes the mean of all four bytes, also of the one that no colour is in. */
	if (half && same_format && to->format->id == D3DFMT_X8R8G8B8) {
		picture whole_to = *to, whole_from = *from;
		whole_to.format = whole_from.format = format_of(D3DFMT_A8R8G8B8);
		return copy_picture(&whole_to, &whole_from, filter, key);
	}
#endif
	const row_source source = {from, filter, key};
	side sides[3] = {{NULL}};
	row_store store = {NULL};
	HRESULT result = E_OUTOFMEMORY;
	D3DXVECTOR4 *const row = ALLOC(to->width * sizeof *row), *const blocks = ALLOC((size_t)(to->width + 8) * 4 * sizeof *blocks);
	store.whole = ALLOC(MAX(from->width, to->width) * sizeof *store.whole);
	if (!row || !blocks || !store.whole)
		goto done;
	if (filtered) {
		if (!make_side(&sides[0], to->width, from->width, way, half) || !make_side(&sides[1], to->height, from->height, way, half) ||
			!make_side(&sides[2], to->depth, from->depth, way, half))
			goto done;
		store.width = to->width;
		store.room = sides[1].most * sides[2].most;
		store.rows = ALLOC((size_t)store.room * store.width * sizeof *store.rows);
		store.keys = ALLOC(store.room * sizeof *store.keys);
		if (!store.rows || !store.keys)
			goto done;
	}
	for (UINT z = 0; z < to->depth; ++z)
		for (UINT y = 0; y < to->height; ++y) {
			memset(row, 0, to->width * sizeof *row);
			if (filtered) {
				const share *const down = &sides[1].shares[y], *const deep = &sides[2].shares[z];
				for (UINT slice = 0; slice < deep->count; ++slice)
					for (UINT line = 0; line < down->count; ++line) {
						const float weight = deep->weights[slice] * down->weights[line];
						const D3DXVECTOR4 *const part = stored_row(&store, &source, &sides[0],
							inside(down->first + (int)line, from->height, (filter & D3DX_FILTER_MIRROR_V) != 0),
							inside(deep->first + (int)slice, from->depth, (filter & D3DX_FILTER_MIRROR_W) != 0));
						for (UINT value = 0; value < 4 * to->width; ++value)
							((float *)row)[value] += ((const float *)part)[value] * weight;
					}
			} else if (way == D3DX_FILTER_NONE || same_size) {
				/* What lies outside the source is transparent black. */
				if (y < from->height && z < from->depth) {
					read_row(&source, y, z, store.whole);
					memcpy(row, store.whole, MIN(to->width, from->width) * sizeof *row);
				}
			} else {
				read_row(&source, (UINT)((UINT64)y * from->height / to->height), (UINT)((UINT64)z * from->depth / to->depth), store.whole);
				for (UINT x = 0; x < to->width; ++x)
					row[x] = store.whole[(UINT64)x * from->width / to->width];
			}
			if (filter & D3DX_FILTER_SRGB_OUT)
				for (UINT x = 0; x < to->width; ++x) {
					row[x].x = from_linear(row[x].x, back);
					row[x].y = from_linear(row[x].y, back);
					row[x].z = from_linear(row[x].z, back);
				}
			change_range(row, to->width, from->format, to->format);
			write_pixels(to, y, z, row, dither, half, blocks);
		}
	result = D3D_OK;
done:
	for (int part = 0; part < 3; ++part)
		free_side(&sides[part]);
	FREE(store.rows);
	FREE(store.keys);
	FREE(store.whole);
	FREE(row);
	FREE(blocks);
	return result;
}
