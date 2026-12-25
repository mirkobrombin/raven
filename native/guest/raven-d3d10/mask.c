/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Masks of the parts of a device's state. */
#include "effect.h"

/* Where each kind of state is in a mask, and how many places it has: a bit for each. */
static const struct {
	BYTE at, places;
} kinds[] = {
	{0, 0},
	{offsetof(D3D10_STATE_BLOCK_MASK, SOBuffers), 1}, {offsetof(D3D10_STATE_BLOCK_MASK, OMRenderTargets), 1},
	{offsetof(D3D10_STATE_BLOCK_MASK, OMDepthStencilState), 1}, {offsetof(D3D10_STATE_BLOCK_MASK, OMBlendState), 1},
	{offsetof(D3D10_STATE_BLOCK_MASK, VS), 1}, {offsetof(D3D10_STATE_BLOCK_MASK, VSSamplers), 16},
	{offsetof(D3D10_STATE_BLOCK_MASK, VSShaderResources), 128}, {offsetof(D3D10_STATE_BLOCK_MASK, VSConstantBuffers), 14},
	{offsetof(D3D10_STATE_BLOCK_MASK, GS), 1}, {offsetof(D3D10_STATE_BLOCK_MASK, GSSamplers), 16},
	{offsetof(D3D10_STATE_BLOCK_MASK, GSShaderResources), 128}, {offsetof(D3D10_STATE_BLOCK_MASK, GSConstantBuffers), 14},
	{offsetof(D3D10_STATE_BLOCK_MASK, PS), 1}, {offsetof(D3D10_STATE_BLOCK_MASK, PSSamplers), 16},
	{offsetof(D3D10_STATE_BLOCK_MASK, PSShaderResources), 128}, {offsetof(D3D10_STATE_BLOCK_MASK, PSConstantBuffers), 14},
	{offsetof(D3D10_STATE_BLOCK_MASK, IAVertexBuffers), 16}, {offsetof(D3D10_STATE_BLOCK_MASK, IAIndexBuffer), 1},
	{offsetof(D3D10_STATE_BLOCK_MASK, IAInputLayout), 1}, {offsetof(D3D10_STATE_BLOCK_MASK, IAPrimitiveTopology), 1},
	{offsetof(D3D10_STATE_BLOCK_MASK, RSViewports), 1}, {offsetof(D3D10_STATE_BLOCK_MASK, RSScissorRects), 1},
	{offsetof(D3D10_STATE_BLOCK_MASK, RSRasterizerState), 1}, {offsetof(D3D10_STATE_BLOCK_MASK, Predication), 1},
};

static HRESULT set_places(D3D10_STATE_BLOCK_MASK *mask, D3D10_DEVICE_STATE_TYPES kind, UINT first, UINT count, BOOL on)
{
	if (!mask || kind <= 0 || (UINT)kind >= COUNT(kinds) || first >= kinds[kind].places || count > kinds[kind].places - first)
		return E_INVALIDARG;
	BYTE *const bytes = (BYTE *)mask + kinds[kind].at;
	for (UINT place = first; place < first + count; ++place)
		bytes[place / 8] = (BYTE)(on ? bytes[place / 8] | 1 << place % 8 : bytes[place / 8] & ~(1 << place % 8));
	return S_OK;
}

HRESULT WINAPI D3D10StateBlockMaskEnableCapture(D3D10_STATE_BLOCK_MASK *mask, D3D10_DEVICE_STATE_TYPES kind, UINT first, UINT count)
{
	return set_places(mask, kind, first, count, TRUE);
}

HRESULT WINAPI D3D10StateBlockMaskDisableCapture(D3D10_STATE_BLOCK_MASK *mask, D3D10_DEVICE_STATE_TYPES kind, UINT first, UINT count)
{
	return set_places(mask, kind, first, count, FALSE);
}

/* Not zero for a place that is captured: its bit as it is in the mask. */
BOOL WINAPI D3D10StateBlockMaskGetSetting(D3D10_STATE_BLOCK_MASK *mask, D3D10_DEVICE_STATE_TYPES kind, UINT place)
{
	if (!mask || kind <= 0 || (UINT)kind >= COUNT(kinds) || place >= kinds[kind].places)
		return FALSE;
	return ((const BYTE *)mask)[kinds[kind].at + place / 8] & 1 << place % 8;
}

static HRESULT fill(D3D10_STATE_BLOCK_MASK *mask, BYTE with)
{
	if (!mask)
		return E_INVALIDARG;
	memset(mask, with, sizeof *mask);
	return S_OK;
}

HRESULT WINAPI D3D10StateBlockMaskEnableAll(D3D10_STATE_BLOCK_MASK *mask)
{
	return fill(mask, 0xff);
}

HRESULT WINAPI D3D10StateBlockMaskDisableAll(D3D10_STATE_BLOCK_MASK *mask)
{
	return fill(mask, 0);
}

#define COMBINE(name, operator) \
	HRESULT WINAPI D3D10StateBlockMask##name(D3D10_STATE_BLOCK_MASK *a, D3D10_STATE_BLOCK_MASK *b, D3D10_STATE_BLOCK_MASK *out) \
	{ \
		if (!a || !b || !out) \
			return E_INVALIDARG; \
		for (size_t index = 0; index < sizeof *out; ++index) \
			((BYTE *)out)[index] = (BYTE)(((const BYTE *)a)[index] operator ((const BYTE *)b)[index]); \
		return S_OK; \
	}
COMBINE(Difference, ^)
COMBINE(Intersect, &)
COMBINE(Union, |)
