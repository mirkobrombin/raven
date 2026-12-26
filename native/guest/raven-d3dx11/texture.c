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

/* Every level of every element, whose bits the caller frees. */
static HRESULT fill_levels(const texture *shape, const image *file, UINT first, DWORD filter, DWORD level_filter, picture *levels)
{
	for (UINT element = 0; element < shape->elements; ++element) {
		level_chain chain = {{NULL}};
		HRESULT result = S_OK;
		BOOL started = FALSE;
		for (UINT level = 0; SUCCEEDED(result) && level < shape->levels; ++level) {
			picture *const to = &levels[element * shape->levels + level], from;
			BOOL srgb;
			result = texture_room(shape, level, to);
			if (FAILED(result))
				break;
			if (first + level < file->info.MipLevels) {
				if (!image_part(file, element, first + level, &from))
					result = E_FAIL;
				else
					result = convert(to, shape->srgb, &from, file->srgb, filter);
				if (SUCCEEDED(result) && level + 1 < shape->levels && first + level + 1 >= file->info.MipLevels) {
					result = chain_start(&chain, &from, pixels_of(file->info.Format, &srgb), file->srgb);
					started = TRUE;
				}
			} else if (started) {
				result = chain_next(&chain, to->width, to->height, to->depth, level_filter);
				if (SUCCEEDED(result))
					result = convert(to, shape->srgb, &chain.kept, chain.srgb, (filter & ~0xff) | D3DX_FILTER_POINT);
			}
		}
		chain_end(&chain);
		if (FAILED(result))
			return result;
	}
	return S_OK;
}

HRESULT create_from_image(device_type *device, const void *data, SIZE_T size, image_load_info *load, resource_type **out)
{
	static const image_load_info usual = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, NULL};
	const image_load_info wish = load ? *load : usual;
	image file;
	texture shape = {NULL};
	DWORD filter, level_filter;
	HRESULT result = image_open(data, size, TRUE, &file);
	if (SUCCEEDED(result) && wish.pSrcInfo)
		*wish.pSrcInfo = file.info;
	if (FAILED(result))
		return result;
	const image_info *const info = &file.info;
	UINT first = wish.FirstMipLevel == (UINT)D3DX_DEFAULT_VALUE || wish.FirstMipLevel == (UINT)D3DX_FROM_FILE ? 0 : wish.FirstMipLevel;
	if (first >= info->MipLevels)
		first = 0;
	shape.dimension = info->ResourceDimension;
	shape.format = wish.Format == (DXGI_FORMAT)D3DX_DEFAULT_VALUE || wish.Format == (DXGI_FORMAT)D3DX_FROM_FILE || !wish.Format ? info->Format : wish.Format;
	shape.pixels = pixels_of(shape.format, &shape.srgb);
	shape.width = given_or(wish.Width, info->Width);
	shape.height = given_or(wish.Height, info->Height);
	shape.depth = given_or(wish.Depth, info->Depth);
	shape.elements = info->ArraySize;
	shape.usage = wish.Usage == (D3D(USAGE))D3DX_DEFAULT_VALUE ? D3D(USAGE_DEFAULT) : wish.Usage;
	shape.misc = (wish.MiscFlags == (UINT)D3DX_DEFAULT_VALUE ? 0 : wish.MiscFlags) | info->MiscFlags;
	if (!filter_of(wish.Filter, D3DX_FILTER_LINEAR, TRUE, &filter) || !filter_of(wish.MipFilter, D3DX_FILTER_BOX, TRUE, &level_filter) || !shape.pixels)
		result = D3DERR_INVALIDCALL;
	else if (shape.dimension != D3D(RESOURCE_DIMENSION_TEXTURE3D) && shape.depth > 1)
		result = E_FAIL;
	if (SUCCEEDED(result)) {
		if (shape.pixels->kind == PIXEL_BLOCK) {
			shape.width = (shape.width + 3) & ~3u;
			shape.height = (shape.height + 3) & ~3u;
		}
		const UINT most = levels_of(shape.width, shape.height, shape.depth);
		shape.levels = wish.MipLevels == (UINT)D3DX_FROM_FILE ? info->MipLevels - first : given_or(wish.MipLevels, most);
		/* Levels cannot be made of the formats that are only copied. */
		if (!is_convertible(shape.pixels) || !is_convertible(file.format))
			shape.levels = MIN(shape.levels, info->MipLevels - first);
		shape.levels = MIN(shape.levels, most);
		const UINT count = shape.levels * shape.elements;
		picture *const levels = ALLOC(count * sizeof *levels);
		D3D(SUBRESOURCE_DATA) *const parts = ALLOC(count * sizeof *parts);
		result = levels && parts ? fill_levels(&shape, &file, first, filter, level_filter, levels) : E_OUTOFMEMORY;
		if (SUCCEEDED(result)) {
			for (UINT index = 0; index < count; ++index) {
				parts[index].pSysMem = levels[index].bits;
				parts[index].SysMemPitch = levels[index].row_pitch;
				parts[index].SysMemSlicePitch = levels[index].slice_pitch;
			}
			result = texture_create(device, &shape, wish.BindFlags == (UINT)D3DX_DEFAULT_VALUE ? D3D(BIND_SHADER_RESOURCE) : wish.BindFlags,
				wish.CpuAccessFlags == (UINT)D3DX_DEFAULT_VALUE ? 0 : wish.CpuAccessFlags, parts, out);
		}
		for (UINT index = 0; levels && index < count; ++index)
			FREE(levels[index].bits);
		FREE(levels);
		FREE(parts);
	}
	image_close(&file);
	return result;
}

/* A box of a texture's first level brought to another: later levels take half of it each. */
static BOOL place_box(const D3D(BOX) *box, UINT level, picture *out, D3D(BOX) *placed)
{
	const D3D(BOX) whole = {0, 0, 0, out->width, out->height, out->depth};
	*placed = whole;
	if (!box)
		return TRUE;
	if (box->left >= box->right || box->top >= box->bottom || box->front >= box->back)
		return FALSE;
	placed->left = MIN(box->left >> level, out->width - 1);
	placed->top = MIN(box->top >> level, out->height - 1);
	placed->front = MIN(box->front >> level, out->depth - 1);
	placed->right = MIN(MAX(box->right >> level, placed->left + 1), out->width);
	placed->bottom = MIN(MAX(box->bottom >> level, placed->top + 1), out->height);
	placed->back = MIN(MAX(box->back >> level, placed->front + 1), out->depth);
	out->x = placed->left;
	out->y = placed->top;
	out->z = placed->front;
	out->width = placed->right - placed->left;
	out->height = placed->bottom - placed->top;
	out->depth = placed->back - placed->front;
	return TRUE;
}

static HRESULT load_element(const texture *from, UINT from_element, const texture *to, UINT to_element, const texture_load_info *wish, UINT count, DWORD filter,
	DWORD level_filter)
{
	level_chain chain = {{NULL}};
	HRESULT result = S_OK;
	for (UINT index = 0; SUCCEEDED(result) && index < count; ++index) {
		const UINT level = wish->DstFirstMip + index, source = wish->SrcFirstMip + index;
		picture target, own;
		D3D(BOX) placed, taken;
		result = wish->pDstBox ? texture_read(to, to_element, level, &target) : texture_room(to, level, &target);
		if (FAILED(result))
			break;
		picture part = target;
		if (!place_box(wish->pDstBox, index, &part, &placed))
			result = D3DERR_INVALIDCALL;
		else if (source < from->levels) {
			result = texture_read(from, from_element, source, &own);
			if (SUCCEEDED(result)) {
				picture piece = own;
				result = place_box(wish->pSrcBox, index, &piece, &taken) ? convert(&part, to->srgb, &piece, from->srgb, filter) : D3DERR_INVALIDCALL;
				if (SUCCEEDED(result) && index + 1 < count && source + 1 >= from->levels)
					result = chain_start(&chain, &piece, piece.format, from->srgb);
				FREE(own.bits);
			}
		} else if (chain.kept.bits) {
			result = chain_next(&chain, part.width, part.height, part.depth, level_filter);
			if (SUCCEEDED(result))
				result = convert(&part, to->srgb, &chain.kept, chain.srgb, (filter & ~0xff) | D3DX_FILTER_POINT);
		}
		if (SUCCEEDED(result))
			result = texture_write(to, to_element, level, NULL, &target);
		FREE(target.bits);
	}
	chain_end(&chain);
	return result;
}

HRESULT WINAPI D3DX(LoadTextureFromTexture)(CONTEXT_FIRST resource_type *from, texture_load_info *load, resource_type *to)
{
	static const texture_load_info usual = {NULL, NULL, 0, 0, -1, 0, 0, -1, -1, -1};
	const texture_load_info wish = load ? *load : usual;
	texture source, target;
	DWORD filter, level_filter;
	HRESULT result = texture_open(CONTEXT, from, &source);
	if (SUCCEEDED(result))
		result = texture_open(CONTEXT, to, &target);
	else
		memset(&target, 0, sizeof target);
	if (SUCCEEDED(result) && (!filter_of(wish.Filter, D3DX_FILTER_LINEAR, FALSE, &filter) || !filter_of(wish.MipFilter, D3DX_FILTER_BOX, FALSE, &level_filter) ||
		target.usage == D3D(USAGE_IMMUTABLE)))
		result = D3DERR_INVALIDCALL;
	if (SUCCEEDED(result)) {
		const UINT levels = wish.DstFirstMip < target.levels ? MIN(wish.NumMips, target.levels - wish.DstFirstMip) : 0;
		const UINT here = wish.SrcFirstElement < source.elements ? source.elements - wish.SrcFirstElement : 0;
		const UINT there = wish.DstFirstElement < target.elements ? target.elements - wish.DstFirstElement : 0, elements = MIN(wish.NumElements, MIN(here, there));
		for (UINT element = 0; SUCCEEDED(result) && element < elements; ++element)
			result = load_element(&source, wish.SrcFirstElement + element, &target, wish.DstFirstElement + element, &wish, levels, filter, level_filter);
	}
	texture_close(&target);
	texture_close(&source);
	return result;
}

HRESULT WINAPI D3DX(FilterTexture)(CONTEXT_FIRST resource_type *resource, UINT first, UINT given)
{
	texture self;
	DWORD filter;
	HRESULT result = texture_open(CONTEXT, resource, &self);
	if (first == (UINT)D3DX_DEFAULT_VALUE)
		first = 0;
	if (SUCCEEDED(result) && (!filter_of(given, D3DX_FILTER_BOX, FALSE, &filter) || self.usage == D3D(USAGE_IMMUTABLE)))
		result = D3DERR_INVALIDCALL;
	for (UINT element = 0; SUCCEEDED(result) && first + 1 < self.levels && element < self.elements; ++element) {
		level_chain chain = {{NULL}};
		picture from;
		result = texture_read(&self, element, first, &from);
		if (FAILED(result))
			break;
		result = chain_start(&chain, &from, from.format, self.srgb);
		FREE(from.bits);
		for (UINT level = first + 1; SUCCEEDED(result) && level < self.levels; ++level) {
			picture to;
			result = texture_room(&self, level, &to);
			if (SUCCEEDED(result))
				result = chain_next(&chain, to.width, to.height, to.depth, filter);
			if (SUCCEEDED(result))
				result = convert(&to, self.srgb, &chain.kept, chain.srgb, D3DX_FILTER_POINT);
			if (SUCCEEDED(result))
				result = texture_write(&self, element, level, NULL, &to);
			FREE(to.bits);
		}
		chain_end(&chain);
	}
	texture_close(&self);
	return result;
}

HRESULT WINAPI D3DX(ComputeNormalMap)(CONTEXT_FIRST DEVICE_KIND(Texture2D) *from, UINT flags, UINT channel, float amplitude, DEVICE_KIND(Texture2D) *to)
{
	const UINT all = D3DX_NORMALMAP_MIRROR_U | D3DX_NORMALMAP_MIRROR_V | D3DX_NORMALMAP_INVERTSIGN | D3DX_NORMALMAP_COMPUTE_OCCLUSION;
	texture source, target;
	if (!channel || channel > D3DX_CHANNEL_LUMINANCE || channel & (channel - 1) || flags & ~all)
		return D3DERR_INVALIDCALL;
	memset(&target, 0, sizeof target);
	HRESULT result = texture_open(CONTEXT, (resource_type *)from, &source);
	if (SUCCEEDED(result))
		result = texture_open(CONTEXT, (resource_type *)to, &target);
	if (SUCCEEDED(result) && (!is_convertible(source.pixels) || !is_convertible(target.pixels)))
		result = D3DERR_INVALIDCALL;
	picture heights = {NULL}, made = {NULL}, out = {NULL};
	if (SUCCEEDED(result))
		result = texture_read(&source, 0, 0, &heights);
	if (SUCCEEDED(result))
		result = make_normals(&heights, flags, channel, amplitude, target.pixels, &made);
	if (SUCCEEDED(result))
		result = texture_room(&target, 0, &out);
	if (SUCCEEDED(result))
		result = convert(&out, FALSE, &made, FALSE, D3DX_FILTER_TRIANGLE);
	if (SUCCEEDED(result))
		result = texture_write(&target, 0, 0, NULL, &out);
	FREE(heights.bits);
	FREE(made.bits);
	FREE(out.bits);
	if (SUCCEEDED(result) && target.levels > 1)
		result = D3DX(FilterTexture)(FIRST_CONTEXT (resource_type *)to, 0, D3DX_DEFAULT_VALUE);
	texture_close(&target);
	texture_close(&source);
	return result;
}

HRESULT WINAPI D3DX(SHProjectCubeMap)(CONTEXT_FIRST UINT order, DEVICE_KIND(Texture2D) *cube, float *red, float *green, float *blue)
{
	texture self;
	picture faces[6] = {{NULL}};
	HRESULT result = texture_open(CONTEXT, (resource_type *)cube, &self);
	if (SUCCEEDED(result) && (!red || order < SH_LOWEST || order > SH_HIGHEST || self.elements < 6 || !(self.misc & D3D(RESOURCE_MISC_TEXTURECUBE)) ||
		!is_convertible(self.pixels)))
		result = D3DERR_INVALIDCALL;
	for (UINT face = 0; SUCCEEDED(result) && face < 6; ++face)
		result = texture_read(&self, face, 0, &faces[face]);
	if (SUCCEEDED(result))
		result = project_cube(order, faces, red, green, blue);
	for (UINT face = 0; face < 6; ++face)
		FREE(faces[face].bits);
	texture_close(&self);
	return result;
}
