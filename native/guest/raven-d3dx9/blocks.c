/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The five compressed formats: blocks of four by four pixels with two colors, and those between them, in eight bytes, after eight more for
 * the alpha of all but the first format. */
#include "d3dx.h"

static WORD word_at(const BYTE *at)
{
	return (WORD)(at[0] | at[1] << 8);
}

static void unpack(WORD color, float out[3])
{
	out[0] = (color >> 11) / 31.0f;
	out[1] = (color >> 5 & 63) / 63.0f;
	out[2] = (color & 31) / 31.0f;
}

static WORD pack(const float color[3])
{
	static const float steps[3] = {31, 63, 31};
	UINT parts[3];
	for (int channel = 0; channel < 3; ++channel)
		parts[channel] = (UINT)(MIN(MAX(color[channel], 0.0f), 1.0f) * steps[channel] + 0.5f);
	return (WORD)(parts[0] << 11 | parts[1] << 5 | parts[2]);
}

/* The four colors two make; with three_only the last is transparent black. */
static void colors_between(WORD first, WORD second, BOOL three_only, float out[4][3])
{
	unpack(first, out[0]);
	unpack(second, out[1]);
	for (int channel = 0; channel < 3; ++channel) {
		out[2][channel] = three_only ? (out[0][channel] + out[1][channel]) / 2 : (2 * out[0][channel] + out[1][channel]) / 3;
		out[3][channel] = three_only ? 0 : (out[0][channel] + 2 * out[1][channel]) / 3;
	}
}

/* The values two of a channel make; signed ones are counted from -127. */
static void alphas_between(int first, int second, BOOL is_signed, float out[8])
{
	const int steps = first > second ? 7 : 5;
	const float whole = is_signed ? 127 : 255;
	out[0] = MAX(first / whole, -1.0f);
	out[1] = MAX(second / whole, -1.0f);
	for (int step = 1; step < steps; ++step)
		out[step + 1] = ((steps - step) * out[0] + step * out[1]) / steps;
	if (steps == 5) {
		out[6] = is_signed ? -1 : 0;
		out[7] = 1;
	}
}

static void decode_channel(const BYTE *block, UINT line, BOOL is_signed, float out[4])
{
	float steps[8];
	UINT64 places = 0;
	alphas_between(is_signed ? (signed char)block[0] : block[0], is_signed ? (signed char)block[1] : block[1], is_signed, steps);
	for (int byte = 0; byte < 6; ++byte)
		places |= (UINT64)block[2 + byte] << (8 * byte);
	for (UINT x = 0; x < 4; ++x)
		out[x] = steps[places >> (3 * (4 * line + x)) & 7];
}

void decode_block_row(D3DFORMAT id, const BYTE *block, UINT line, D3DXVECTOR4 out[4])
{
	if (id == FORMAT_BC4 || id == FORMAT_BC4_SIGNED || id == FORMAT_BC5 || id == FORMAT_BC5_SIGNED) {
		const BOOL is_signed = id == FORMAT_BC4_SIGNED || id == FORMAT_BC5_SIGNED;
		float red[4], green[4] = {0};
		decode_channel(block, line, is_signed, red);
		if (id == FORMAT_BC5 || id == FORMAT_BC5_SIGNED)
			decode_channel(block + 8, line, is_signed, green);
		for (UINT x = 0; x < 4; ++x) {
			const D3DXVECTOR4 color = {red[x], green[x], 0, 1};
			out[x] = color;
		}
		return;
	}
	const BYTE *const colors = id == D3DFMT_DXT1 ? block : block + 8;
	const WORD first = word_at(colors), second = word_at(colors + 2);
	const BOOL three_only = id == D3DFMT_DXT1 && first <= second;
	float choices[4][3], alphas[4];
	colors_between(first, second, three_only, choices);
	if (id == D3DFMT_DXT4 || id == D3DFMT_DXT5)
		decode_channel(block, line, FALSE, alphas);
	for (UINT x = 0; x < 4; ++x) {
		const UINT choice = colors[4 + line] >> (2 * x) & 3;
		out[x].x = choices[choice][0];
		out[x].y = choices[choice][1];
		out[x].z = choices[choice][2];
		if (id == D3DFMT_DXT1)
			out[x].w = three_only && choice == 3 ? 0 : 1;
		else if (id == D3DFMT_DXT2 || id == D3DFMT_DXT3)
			out[x].w = (word_at(block + 2 * line) >> (4 * x) & 15) / 15.0f;
		else
			out[x].w = alphas[x];
	}
}

static float distance(const float a[3], const float b[3])
{
	const float r = a[0] - b[0], g = a[1] - b[1], blue = a[2] - b[2];
	return r * r + g * g + blue * blue;
}

/* Which of the colors each pixel is nearest to; the answer is how far they are in all. */
static float choose(const float pixels[16][3], const BYTE used[16], const float colors[4][3], int count, BYTE choices[16])
{
	float whole = 0;
	for (int pixel = 0; pixel < 16; ++pixel) {
		if (!used[pixel]) {
			choices[pixel] = 3;
			continue;
		}
		float best = 1e30f;
		for (int color = 0; color < count; ++color) {
			const float gap = distance(pixels[pixel], colors[color]);
			if (gap < best) {
				best = gap;
				choices[pixel] = (BYTE)color;
			}
		}
		whole += best;
	}
	return whole;
}

/* The two ends of the line the colors lie along: through their mean, in the direction they differ most. */
static void ends_of(const float pixels[16][3], const BYTE used[16], float ends[2][3])
{
	float mean[3] = {0}, spread[6] = {0}, axis[3] = {1, 1, 1};
	int count = 0;
	for (int pixel = 0; pixel < 16; ++pixel)
		if (used[pixel]) {
			for (int channel = 0; channel < 3; ++channel)
				mean[channel] += pixels[pixel][channel];
			++count;
		}
	for (int channel = 0; channel < 3; ++channel)
		mean[channel] /= MAX(count, 1);
	for (int pixel = 0; pixel < 16; ++pixel)
		if (used[pixel]) {
			const float r = pixels[pixel][0] - mean[0], g = pixels[pixel][1] - mean[1], b = pixels[pixel][2] - mean[2];
			spread[0] += r * r;
			spread[1] += r * g;
			spread[2] += r * b;
			spread[3] += g * g;
			spread[4] += g * b;
			spread[5] += b * b;
		}
	for (int round = 0; round < 8; ++round) {
		const float next[3] = {spread[0] * axis[0] + spread[1] * axis[1] + spread[2] * axis[2],
			spread[1] * axis[0] + spread[3] * axis[1] + spread[4] * axis[2], spread[2] * axis[0] + spread[4] * axis[1] + spread[5] * axis[2]};
		const float length = root(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
		if (length < 1e-12f)
			break;
		for (int channel = 0; channel < 3; ++channel)
			axis[channel] = next[channel] / length;
	}
	const float square = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
	float low = 0, high = 0;
	for (int pixel = 0; pixel < 16; ++pixel)
		if (used[pixel]) {
			const float along = ((pixels[pixel][0] - mean[0]) * axis[0] + (pixels[pixel][1] - mean[1]) * axis[1] +
				(pixels[pixel][2] - mean[2]) * axis[2]) / square;
			low = MIN(low, along);
			high = MAX(high, along);
		}
	for (int channel = 0; channel < 3; ++channel) {
		ends[0][channel] = mean[channel] + high * axis[channel];
		ends[1][channel] = mean[channel] + low * axis[channel];
	}
}

/* The ends that fit the choices made best, by least squares; no answer when every pixel took the same one. */
static BOOL better_ends(const float pixels[16][3], const BYTE used[16], const BYTE choices[16], BOOL three_only, float ends[2][3])
{
	static const float shares[2][4] = {{1, 0, 2.0f / 3, 1.0f / 3}, {1, 0, 0.5f, 0}};
	float aa = 0, ab = 0, bb = 0, ax[3] = {0}, bx[3] = {0};
	for (int pixel = 0; pixel < 16; ++pixel) {
		if (!used[pixel])
			continue;
		const float a = shares[three_only][choices[pixel]], b = 1 - a;
		aa += a * a;
		ab += a * b;
		bb += b * b;
		for (int channel = 0; channel < 3; ++channel) {
			ax[channel] += a * pixels[pixel][channel];
			bx[channel] += b * pixels[pixel][channel];
		}
	}
	const float whole = aa * bb - ab * ab;
	if (whole < 1e-6f)
		return FALSE;
	for (int channel = 0; channel < 3; ++channel) {
		ends[0][channel] = (ax[channel] * bb - bx[channel] * ab) / whole;
		ends[1][channel] = (bx[channel] * aa - ax[channel] * ab) / whole;
	}
	return TRUE;
}

static void encode_colors(const float pixels[16][3], const BYTE used[16], BOOL three_only, BYTE *out)
{
	float ends[2][3], best = 1e30f;
	WORD kept[2] = {0};
	BYTE kept_choices[16] = {0};
	ends_of(pixels, used, ends);
	for (int round = 0; round < 3; ++round) {
		WORD packed[2] = {pack(ends[0]), pack(ends[1])};
		/* The order of the two says which of the two forms a block has. */
		if (three_only ? packed[0] > packed[1] : packed[0] < packed[1]) {
			const WORD first = packed[0];
			packed[0] = packed[1];
			packed[1] = first;
		}
		float colors[4][3];
		BYTE choices[16];
		const BOOL three = three_only || packed[0] == packed[1];
		colors_between(packed[0], packed[1], three, colors);
		const float gap = choose(pixels, used, colors, packed[0] == packed[1] ? 1 : three ? 3 : 4, choices);
		if (gap < best) {
			best = gap;
			memcpy(kept, packed, sizeof kept);
			memcpy(kept_choices, choices, sizeof choices);
		}
		if (!better_ends(pixels, used, choices, three, ends))
			break;
	}
	for (int end = 0; end < 2; ++end) {
		out[2 * end] = (BYTE)kept[end];
		out[2 * end + 1] = (BYTE)(kept[end] >> 8);
	}
	for (int line = 0; line < 4; ++line) {
		const BYTE *const four = kept_choices + 4 * line;
		out[4 + line] = (BYTE)(four[0] | four[1] << 2 | four[2] << 4 | four[3] << 6);
	}
}

/* Eight steps between the lowest and the highest value, or six and the two limits when those are among the pixels. */
static void encode_channel(const float values[16], BOOL is_signed, BYTE *out)
{
	const int bottom = is_signed ? -127 : 0, top = is_signed ? 127 : 255;
	int low = top, high = bottom, inner_low = top, inner_high = bottom;
	for (int pixel = 0; pixel < 16; ++pixel) {
		const int value = (int)floor(MIN(MAX(values[pixel], is_signed ? -1.0f : 0.0f), 1.0f) * top + 0.5);
		low = MIN(low, value);
		high = MAX(high, value);
		if (value > bottom && value < top) {
			inner_low = MIN(inner_low, value);
			inner_high = MAX(inner_high, value);
		}
	}
	float least = 1e30f;
	for (int form = 0; form < 2; ++form) {
		const int first = form ? MIN(inner_low, inner_high) : high, second = form ? MAX(inner_low, inner_high) : low;
		if (form ? first > second : first < second)
			continue;
		float steps[8], gap = 0;
		UINT64 places = 0;
		alphas_between(first, second, is_signed, steps);
		for (int pixel = 0; pixel < 16; ++pixel) {
			float best = 1e30f;
			UINT choice = 0;
			for (UINT step = 0; step < 8; ++step) {
				const float away = (values[pixel] - steps[step]) * (values[pixel] - steps[step]);
				if (away < best) {
					best = away;
					choice = step;
				}
			}
			gap += best;
			places |= (UINT64)choice << (3 * pixel);
		}
		if (gap >= least)
			continue;
		least = gap;
		out[0] = (BYTE)first;
		out[1] = (BYTE)second;
		for (int byte = 0; byte < 6; ++byte)
			out[2 + byte] = (BYTE)(places >> (8 * byte));
	}
}

void encode_block(D3DFORMAT id, const D3DXVECTOR4 pixels[16], BYTE *block)
{
	float colors[16][3], channel[16];
	BYTE used[16];
	BOOL holes = FALSE;
	if (id == FORMAT_BC4 || id == FORMAT_BC4_SIGNED || id == FORMAT_BC5 || id == FORMAT_BC5_SIGNED) {
		for (int part = 0; part < (id == FORMAT_BC5 || id == FORMAT_BC5_SIGNED ? 2 : 1); ++part) {
			for (int pixel = 0; pixel < 16; ++pixel)
				channel[pixel] = part ? pixels[pixel].y : pixels[pixel].x;
			encode_channel(channel, id == FORMAT_BC4_SIGNED || id == FORMAT_BC5_SIGNED, block + 8 * part);
		}
		return;
	}
	for (int pixel = 0; pixel < 16; ++pixel) {
		colors[pixel][0] = pixels[pixel].x;
		colors[pixel][1] = pixels[pixel].y;
		colors[pixel][2] = pixels[pixel].z;
		used[pixel] = id != D3DFMT_DXT1 || pixels[pixel].w >= 0.5f;
		holes |= !used[pixel];
	}
	if (id == D3DFMT_DXT1) {
		encode_colors(colors, used, holes, block);
		return;
	}
	if (id == D3DFMT_DXT2 || id == D3DFMT_DXT3)
		for (int line = 0; line < 4; ++line) {
			UINT row = 0;
			for (int x = 0; x < 4; ++x)
				row |= (UINT)(MIN(MAX(pixels[4 * line + x].w, 0.0f), 1.0f) * 15 + 0.5f) << (4 * x);
			block[2 * line] = (BYTE)row;
			block[2 * line + 1] = (BYTE)(row >> 8);
		}
	else {
		for (int pixel = 0; pixel < 16; ++pixel)
			channel[pixel] = pixels[pixel].w;
		encode_channel(channel, FALSE, block);
	}
	encode_colors(colors, used, FALSE, block + 8);
}
