/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What a program sets on a Direct3D device, and how the card is set for it. Most states kept their numbers up to Direct3D 9. */
#include "direct3d.h"

/* States of the card that the old versions have under another number or not at all. */
enum { CARD_DEPTH_BIAS = 195, CARD_WORLD = 256, SAMPLER_U = 1, SAMPLER_V, SAMPLER_W, SAMPLER_BORDER, SAMPLER_MAG, SAMPLER_MIN, SAMPLER_MIP, SAMPLER_BIAS, SAMPLER_MOST, SAMPLER_ANISOTROPY };

static DWORD bits(float value)
{
	DWORD out;
	memcpy(&out, &value, sizeof out);
	return out;
}

/* ---- the first values ---- */

void first_settings(device *self)
{
	settings *const now = &self->now;
	now->by_face = self->version == DEVICE_7;
	self->light_states[D3DLIGHTSTATE_COLORVERTEX] = TRUE;
	static const struct { BYTE state; DWORD value; } first[] = {{D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE}, {D3DRENDERSTATE_FILLMODE, D3DFILL_SOLID}, {D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD},
		{D3DRENDERSTATE_ROP2, R2_COPYPEN}, {D3DRENDERSTATE_PLANEMASK, ~0U}, {D3DRENDERSTATE_ZWRITEENABLE, TRUE}, {D3DRENDERSTATE_LASTPIXEL, TRUE}, {D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE},
		{D3DRENDERSTATE_DESTBLEND, D3DBLEND_ZERO}, {D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE}, {D3DRENDERSTATE_CULLMODE, D3DCULL_CCW}, {D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL},
		{D3DRENDERSTATE_ALPHAFUNC, D3DCMP_ALWAYS}, {D3DRENDERSTATE_STENCILFAIL, D3DSTENCILOP_KEEP}, {D3DRENDERSTATE_STENCILZFAIL, D3DSTENCILOP_KEEP}, {D3DRENDERSTATE_STENCILPASS, D3DSTENCILOP_KEEP},
		{D3DRENDERSTATE_STENCILFUNC, D3DCMP_ALWAYS}, {D3DRENDERSTATE_STENCILMASK, ~0U}, {D3DRENDERSTATE_STENCILWRITEMASK, ~0U}, {D3DRENDERSTATE_TEXTUREFACTOR, ~0U}, {D3DRENDERSTATE_CLIPPING, TRUE},
		{D3DRENDERSTATE_LIGHTING, TRUE}, {D3DRENDERSTATE_COLORVERTEX, TRUE}, {D3DRENDERSTATE_LOCALVIEWER, TRUE}, {D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1},
		{D3DRENDERSTATE_SPECULARMATERIALSOURCE, D3DMCS_COLOR2}, {D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_NEAREST}, {D3DRENDERSTATE_TEXTUREMIN, D3DFILTER_NEAREST}, {D3DRENDERSTATE_TEXTUREADDRESS, D3DTADDRESS_WRAP},
		{D3DRENDERSTATE_TEXTUREADDRESSU, D3DTADDRESS_WRAP}, {D3DRENDERSTATE_TEXTUREADDRESSV, D3DTADDRESS_WRAP}, {D3DRENDERSTATE_ANISOTROPY, 1}};
	for (int at = 0; at < (int)ARRAYSIZE(first); ++at)
		now->render[first[at].state] = first[at].value;
	now->render[D3DRENDERSTATE_ZENABLE] = self->depth != NULL;
	now->render[D3DRENDERSTATE_FOGTABLEEND] = bits(1);
	now->render[D3DRENDERSTATE_FOGTABLEDENSITY] = bits(1);
	/* As the first versions had it. */
	if (self->version <= DEVICE_2) {
		now->render[D3DRENDERSTATE_TEXTUREPERSPECTIVE] = FALSE;
		now->render[D3DRENDERSTATE_SPECULARENABLE] = TRUE;
	}
	/* Before the sixth version the texture's key always counted. */
	now->render[D3DRENDERSTATE_COLORKEYENABLE] = self->version == DEVICE_1;
	for (int stage = 0; stage < STAGES; ++stage) {
		DWORD *const values = now->stage[stage];
		values[D3DTSS_COLOROP] = stage ? D3DTOP_DISABLE : D3DTOP_MODULATE;
		values[D3DTSS_ALPHAOP] = stage ? D3DTOP_DISABLE : D3DTOP_SELECTARG1;
		values[D3DTSS_COLORARG1] = values[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
		values[D3DTSS_COLORARG2] = values[D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
		values[D3DTSS_ADDRESS] = values[D3DTSS_ADDRESSU] = values[D3DTSS_ADDRESSV] = now->around[stage][0] = now->around[stage][1] = D3DTADDRESS_WRAP;
		values[D3DTSS_MAGFILTER] = D3DTFG_POINT;
		values[D3DTSS_MINFILTER] = D3DTFN_POINT;
		values[D3DTSS_MIPFILTER] = D3DTFP_NONE;
		values[D3DTSS_MAXANISOTROPY] = 1;
	}
	for (int at = 0; at < TRANSFORMS; ++at)
		for (int row = 0; row < 4; ++row)
			((float *)&now->transforms[at])[row * 5] = 1;
	now->view = (D3DVIEWPORT7){0, 0, self->target->about.dwWidth, self->target->about.dwHeight, 0, 1};
}

static void replace_texture(settings *in, DWORD stage, surface *texture)
{
	surface *const before = in->textures[stage];
	if (texture && in->by_face)
		surface_face(texture, FACE_7);
	else if (texture)
		keep_surface(texture);
	in->textures[stage] = texture;
	if (before && in->by_face)
		release_face(&before->faces[FACE_7]);
	else if (before)
		drop_surface(before);
}

state_answer state_kind(const device *self, DWORD state)
{
	static const BYTE refused[] = {1, 3, 5, 6, 11, 12, 13, 17, 18, 21, 31, 32, 39, 43, 44, 45, 46, 49, 51}, unknown[] = {0, 42, 50, 61, 62, 63, 149, 150, 153, 154};
	if (!state && self->version != DEVICE_7)
		return STATE_REFUSED;
	if (state >= STATES || (state >= 96 && state < 128))
		return STATE_UNKNOWN;
	for (int at = 0; at < (int)ARRAYSIZE(unknown); ++at)
		if (unknown[at] == state)
			return STATE_UNKNOWN;
	/* Light had states of its own before the seventh version. */
	if (self->version != DEVICE_7)
		return state == D3DRENDERSTATE_TRANSLUCENTSORTINDEPENDENT || (state >= D3DRENDERSTATE_CLIPPING && state <= D3DRENDERSTATE_EMISSIVEMATERIALSOURCE) ||
			state == D3DRENDERSTATE_VERTEXBLEND || state == D3DRENDERSTATE_CLIPPLANEENABLE ? STATE_UNKNOWN : STATE_KNOWN;
	for (int at = 0; at < (int)ARRAYSIZE(refused); ++at)
		if (refused[at] == state)
			return STATE_REFUSED;
	return state >= 64 && state < 96 ? STATE_REFUSED : STATE_KNOWN;
}
