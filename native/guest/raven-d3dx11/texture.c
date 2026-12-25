/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Textures made of images and of each other, with the levels the source lacks. */
#include "helper.h"

BOOL filter_of(UINT given, UINT usual, BOOL zero_is_usual, DWORD *out)
{
	*out = given == (UINT)D3DX_DEFAULT_VALUE || (!given && zero_is_usual) ? usual : given;
	return (*out & 0xff) >= D3DX_FILTER_NONE && (*out & 0xff) <= D3DX_FILTER_BOX;
}

/* Colors go between formats that keep them as screens show them and those that do not. */
HRESULT convert(const picture *to, BOOL to_srgb, const picture *from, BOOL from_srgb, DWORD filter)
{
	const BOOL same = to->format == from->format && to->width == from->width && to->height == from->height && to->depth == from->depth;
	if (!same && !(is_convertible(to->format) && is_convertible(from->format)))
		return D3DERR_INVALIDCALL;
	if (from_srgb)
		filter |= D3DX_FILTER_SRGB_IN;
	if (to_srgb)
		filter |= D3DX_FILTER_SRGB_OUT;
	return copy_picture(to, from, filter, 0);
}

static HRESULT level_room(const pixel_format *format, picture *out, UINT width, UINT height, UINT depth)
{
	const UINT pitch = row_bytes(format, width);
	const picture made = {format, ALLOC((size_t)pitch * height * depth), pitch, pitch * height, 0, 0, 0, width, height, depth, width, height, NULL};
	*out = made;
	return made.bits ? S_OK : E_OUTOFMEMORY;
}

void chain_end(level_chain *chain)
{
	FREE(chain->kept.bits);
	chain->kept.bits = NULL;
}

/* What the next levels are made of: the last level that the source has, in the format that its description
 * names. Each one after it is rounded to what that holds. Blocks and pairs of
 * pixels, which have no pixels of their own, are kept as numbers. */
HRESULT chain_start(level_chain *chain, const picture *from, const pixel_format *kept, BOOL srgb)
{
	chain_end(chain);
	if (!is_convertible(from->format))
		return D3DERR_INVALIDCALL;
	const BOOL alone = kept && kept->kind != PIXEL_BLOCK && kept->kind != PIXEL_PAIR;
	HRESULT result = level_room(alone ? kept : format_of(D3DFMT_A32B32G32R32F), &chain->kept, from->width, from->height, from->depth);
	chain->srgb = srgb;
	if (SUCCEEDED(result))
		result = copy_picture(&chain->kept, from, D3DX_FILTER_NONE, 0);
	return result;
}

HRESULT chain_next(level_chain *chain, UINT width, UINT height, UINT depth, DWORD filter)
{
	picture next;
	HRESULT result = level_room(chain->kept.format, &next, width, height, depth);
	/* Half of an odd side takes its middle, as a card's own sampling between pixels does. */
	if ((filter & 0xff) == D3DX_FILTER_BOX)
		filter = (filter & ~0xff) | D3DX_FILTER_LINEAR;
	if (SUCCEEDED(result))
		result = copy_picture(&next, &chain->kept, filter | (chain->srgb ? D3DX_FILTER_SRGB_IN | D3DX_FILTER_SRGB_OUT : 0), 0);
	if (FAILED(result)) {
		FREE(next.bits);
		return result;
	}
	chain_end(chain);
	chain->kept = next;
	return S_OK;
}

static UINT given_or(UINT given, UINT usual)
{
	return given == (UINT)D3DX_DEFAULT_VALUE || given == (UINT)D3DX_FROM_FILE || !given ? usual : given;
}

static UINT levels_of(UINT width, UINT height, UINT depth)
{
	UINT levels = 1;
	for (UINT most = MAX(MAX(width, height), depth); most > 1; most >>= 1)
		++levels;
	return levels;
}
