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
