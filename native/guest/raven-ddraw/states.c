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

void drop_settings(settings *from)
{
	for (int stage = 0; stage < STAGES; ++stage)
		replace_texture(from, stage, NULL);
	release(from->lamps);
	memset(from, 0, sizeof *from);
}

/* ---- giving them to the card ---- */

static BOOL shared(DWORD state)
{
	static const BYTE same[] = {7, 8, 9, 14, 15, 16, 19, 20, 22, 23, 24, 25, 26, 27, 28, 29, 34, 35, 36, 37, 38, 48, 52, 53, 54, 55, 56, 57, 58, 59, 60, 128, 129, 130, 131, 132, 133, 134, 135, 136, 139, 140, 141, 142,
		143, 145, 146, 147, 148, 151, 152};
	for (int at = 0; at < (int)ARRAYSIZE(same); ++at)
		if (same[at] == state)
			return TRUE;
	return FALSE;
}

static void send_render(device *self, DWORD state)
{
	card *const on = self->owner->card;
	DWORD value = self->now.render[state];
	if (state == D3DRENDERSTATE_ZBIAS) {
		card_state(on, CARD_DEPTH_BIAS, bits(-(float)(int)value / 60000.0f));
	} else if (shared(state)) {
		if (state == D3DRENDERSTATE_SHADEMODE && value == D3DSHADE_PHONG)
			value = D3DSHADE_GOURAUD;
		if (state == D3DRENDERSTATE_ZENABLE && !self->depth)
			value = FALSE;
		card_state(on, state, value);
	}
}

static void send_stage(device *self, DWORD stage, DWORD state)
{
	card *const on = self->owner->card;
	const DWORD value = self->now.stage[stage][state];
	switch (state) {
	case D3DTSS_ADDRESS: case D3DTSS_ADDRESSU: case D3DTSS_ADDRESSV:
		card_sampler(on, stage, SAMPLER_U, self->now.around[stage][0]);
		card_sampler(on, stage, SAMPLER_V, self->now.around[stage][1]);
		card_sampler(on, stage, SAMPLER_W, self->now.around[stage][1]);
		break;
	case D3DTSS_BORDERCOLOR: card_sampler(on, stage, SAMPLER_BORDER, value); break;
	case D3DTSS_MAGFILTER: card_sampler(on, stage, SAMPLER_MAG, value == D3DTFG_POINT ? 1 : value == D3DTFG_ANISOTROPIC ? 3 : 2); break;
	case D3DTSS_MINFILTER: card_sampler(on, stage, SAMPLER_MIN, value); break;
	case D3DTSS_MIPFILTER: card_sampler(on, stage, SAMPLER_MIP, value ? value - 1 : 0); break;
	case D3DTSS_MIPMAPLODBIAS: card_sampler(on, stage, SAMPLER_BIAS, value); break;
	case D3DTSS_MAXMIPLEVEL: card_sampler(on, stage, SAMPLER_MOST, value); break;
	case D3DTSS_MAXANISOTROPY: card_sampler(on, stage, SAMPLER_ANISOTROPY, value); break;
	default: card_stage(on, stage, state, value); break;
	}
}

static void send_transform(device *self, DWORD state)
{
	card *const on = self->owner->card;
	const D3DMATRIX *const matrix = &self->now.transforms[state];
	if (state == D3DTRANSFORMSTATE_WORLD) {
		card_transform(on, CARD_WORLD, (const float *)matrix);
	} else if (state >= D3DTRANSFORMSTATE_WORLD1 && state <= D3DTRANSFORMSTATE_WORLD3) {
		card_transform(on, CARD_WORLD + 1 + state - D3DTRANSFORMSTATE_WORLD1, (const float *)matrix);
	} else if (state == D3DTRANSFORMSTATE_PROJECTION && self->current) {
		D3DMATRIX volume, both;
		view_volume(self->current, &volume);
		multiply(&both, matrix, &volume);
		card_transform(on, state, (const float *)&both);
	} else if (state == D3DTRANSFORMSTATE_VIEW || state == D3DTRANSFORMSTATE_PROJECTION || state >= D3DTRANSFORMSTATE_TEXTURE0) {
		card_transform(on, state, (const float *)matrix);
	}
}

/* The card wants the part of the viewport that lies on the target. */
static void send_view(device *self)
{
	const D3DVIEWPORT7 *const now = &self->now.view;
	const DWORD width = self->target->about.dwWidth, height = self->target->about.dwHeight;
	if (now->dwX < width && now->dwY < height)
		card_viewport(self->owner->card, now->dwX, now->dwY, min(now->dwWidth, width - now->dwX), min(now->dwHeight, height - now->dwY), now->dvMinZ, now->dvMaxZ);
}

/* A light of the seventh version has the same fields in the same order as the card's. */
static void send_lamp(device *self, DWORD index)
{
	const lamp *const from = &self->now.lamps[index];
	D3DLIGHT7 about = from->about;
	/* The card has no light that lies at a place and does not fade: one that reaches everywhere is the same. */
	if (about.dltType == D3DLIGHT_PARALLELPOINT || about.dltType == D3DLIGHT_GLSPOT) {
		about.dltType = D3DLIGHT_POINT;
		about.dvRange = 1e18f;
		about.dvAttenuation0 = 1;
		about.dvAttenuation1 = about.dvAttenuation2 = 0;
	}
	card_light(self->owner->card, index, &about);
	card_light_on(self->owner->card, index, from->on);
}

static BOOL drawing(const device *self) { return self->owner->drawing == self; }

static void send_all(device *self)
{
	settings *const now = &self->now;
	for (DWORD state = 0; state < STATES; ++state)
		send_render(self, state);
	for (DWORD stage = 0; stage < STAGES; ++stage)
		for (DWORD state = 1; state < STAGE_STATES; ++state)
			send_stage(self, stage, state);
	for (DWORD state = 1; state < TRANSFORMS; ++state)
		send_transform(self, state);
	send_view(self);
	card_material(self->owner->card, &now->material);
	for (DWORD index = 0; index < CLIP_PLANES; ++index)
		card_plane(self->owner->card, index, now->planes[index]);
	for (DWORD index = 0; index < now->lamp_count; ++index)
		if (now->lamps[index].set)
			send_lamp(self, index);
}

/* ---- setting ---- */

/* The states of the first versions that stand for one of the first stage. */
static BOOL as_stage(DWORD state, DWORD value, DWORD *out, DWORD *with)
{
	*with = value;
	switch (state) {
	case D3DRENDERSTATE_TEXTUREADDRESS: *out = D3DTSS_ADDRESS; return TRUE;
	case D3DRENDERSTATE_TEXTUREADDRESSU: *out = D3DTSS_ADDRESSU; return TRUE;
	case D3DRENDERSTATE_TEXTUREADDRESSV: *out = D3DTSS_ADDRESSV; return TRUE;
	case D3DRENDERSTATE_BORDERCOLOR: *out = D3DTSS_BORDERCOLOR; return TRUE;
	case D3DRENDERSTATE_MIPMAPLODBIAS: *out = D3DTSS_MIPMAPLODBIAS; return TRUE;
	case D3DRENDERSTATE_ANISOTROPY: *out = D3DTSS_MAXANISOTROPY; return TRUE;
	case D3DRENDERSTATE_TEXTUREMAG:
		*out = D3DTSS_MAGFILTER;
		*with = value == D3DFILTER_LINEAR || value == D3DFILTER_MIPLINEAR || value == D3DFILTER_LINEARMIPLINEAR ? D3DTFG_LINEAR : D3DTFG_POINT;
		return TRUE;
	case D3DRENDERSTATE_TEXTUREMIN:
		*out = D3DTSS_MINFILTER;
		*with = value == D3DFILTER_LINEAR || value == D3DFILTER_MIPLINEAR || value == D3DFILTER_LINEARMIPLINEAR ? D3DTFN_LINEAR : D3DTFN_POINT;
		return TRUE;
	default: return FALSE;
	}
}

/* What the first versions call blending a texture, as operations of the first stage. */
static void blend_texture(device *self)
{
	static const BYTE operations[][4] = {{0}, {D3DTOP_SELECTARG1, D3DTOP_SELECTARG1}, {D3DTOP_MODULATE, D3DTOP_SELECTARG1}, {D3DTOP_BLENDTEXTUREALPHA, D3DTOP_SELECTARG2}, {D3DTOP_MODULATE, D3DTOP_MODULATE},
		{D3DTOP_SELECTARG1, D3DTOP_SELECTARG1}, {D3DTOP_MODULATE, D3DTOP_SELECTARG1}, {D3DTOP_SELECTARG1, D3DTOP_SELECTARG1}, {D3DTOP_ADD, D3DTOP_SELECTARG2}};
	const DWORD wanted = self->now.render[D3DRENDERSTATE_TEXTUREMAPBLEND];
	if (!wanted || wanted >= ARRAYSIZE(operations))
		return;
	set_stage(self, 0, D3DTSS_COLOROP, operations[wanted][0]);
	set_stage(self, 0, D3DTSS_ALPHAOP, operations[wanted][1]);
	set_stage(self, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	set_stage(self, 0, D3DTSS_COLORARG2, D3DTA_CURRENT);
	set_stage(self, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	set_stage(self, 0, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
}

void set_render(device *self, DWORD state, DWORD value)
{
	DWORD stage_state, stage_value;
	if (state >= STATES)
		return;
	if (self->recording) {
		self->recording->values.render[state] = value;
		self->recording->held.render[state] = TRUE;
		return;
	}
	self->now.render[state] = value;
	/* The texture is seen again after its operations were set by themselves. */
	if (state == D3DRENDERSTATE_TEXTUREMAPBLEND) {
		blend_texture(self);
	} else if (state == D3DRENDERSTATE_TEXTUREHANDLE && self->version != DEVICE_7) {
		set_texture(self, 0, named_object(value, NAMED_TEXTURE));
	} else if (self->version != DEVICE_7 && (state == D3DRENDERSTATE_WRAPU || state == D3DRENDERSTATE_WRAPV)) {
		const DWORD bit = state == D3DRENDERSTATE_WRAPU ? D3DWRAP_U : D3DWRAP_V, before = self->now.render[D3DRENDERSTATE_WRAP0];
		set_render(self, D3DRENDERSTATE_WRAP0, value ? before | bit : before & ~bit);
	} else if (self->version != DEVICE_7 && as_stage(state, value, &stage_state, &stage_value)) {
		set_stage(self, 0, stage_state, stage_value);
		if (state == D3DRENDERSTATE_TEXTUREMIN)
			set_stage(self, 0, D3DTSS_MIPFILTER, value == D3DFILTER_MIPNEAREST || value == D3DFILTER_MIPLINEAR ? D3DTFP_POINT : value >= D3DFILTER_LINEARMIPNEAREST ? D3DTFP_LINEAR : D3DTFP_NONE);
	} else if (drawing(self)) {
		send_render(self, state);
	}
}

void set_stage(device *self, DWORD stage, DWORD state, DWORD value)
{
	if (stage >= STAGES || !state || state >= STAGE_STATES)
		return;
	if (self->recording) {
		self->recording->values.stage[stage][state] = value;
		self->recording->held.stage[stage][state] = TRUE;
		return;
	}
	self->now.stage[stage][state] = value;
	if (state == D3DTSS_ADDRESS || state == D3DTSS_ADDRESSU)
		self->now.around[stage][0] = value;
	if (state == D3DTSS_ADDRESS || state == D3DTSS_ADDRESSV)
		self->now.around[stage][1] = value;
	if (drawing(self))
		send_stage(self, stage, state);
}

void set_texture(device *self, DWORD stage, surface *texture)
{
	if (stage >= STAGES)
		return;
	if (self->recording)
		self->recording->held.textures[stage] = TRUE;
	replace_texture(self->recording ? &self->recording->values : &self->now, stage, texture);
}

void set_transform(device *self, DWORD state, const D3DMATRIX *matrix)
{
	if (!state || state >= TRANSFORMS)
		return;
	if (self->recording) {
		self->recording->values.transforms[state] = *matrix;
		self->recording->held.transforms[state] = TRUE;
		return;
	}
	self->now.transforms[state] = *matrix;
	if (drawing(self))
		send_transform(self, state);
}

void set_view(device *self, const D3DVIEWPORT7 *about)
{
	if (self->recording) {
		self->recording->values.view = *about;
		self->recording->held.view = TRUE;
		return;
	}
	self->now.view = *about;
	if (drawing(self)) {
		send_view(self);
		send_transform(self, D3DTRANSFORMSTATE_PROJECTION);
	}
}

void set_material(device *self, const D3DMATERIAL7 *about)
{
	if (self->recording) {
		self->recording->values.material = *about;
		self->recording->held.material = TRUE;
		return;
	}
	self->now.material = *about;
	if (drawing(self))
		card_material(self->owner->card, about);
}

/* A plane there is no room for goes nowhere. */
void set_plane(device *self, DWORD index, const float *plane)
{
	if (index >= CLIP_PLANES)
		return;
	settings *const to = self->recording ? &self->recording->values : &self->now;
	memcpy(to->planes[index], plane, sizeof to->planes[index]);
	if (self->recording)
		self->recording->held.planes[index] = TRUE;
	else if (drawing(self))
		card_plane(self->owner->card, index, plane);
}

static BOOL more_lamps(settings *in, DWORD index)
{
	if (index < in->lamp_count)
		return TRUE;
	const DWORD room = max(index + 1, in->lamp_count * 2);
	lamp *const more = room < 65536 ? grab(room * sizeof *more) : NULL;
	if (!more)
		return FALSE;
	if (in->lamp_count)
		memcpy(more, in->lamps, in->lamp_count * sizeof *more);
	release(in->lamps);
	in->lamps = more;
	in->lamp_count = room;
	return TRUE;
}
static BOOL more_marks(marks *in, DWORD index)
{
	if (index < in->lamp_count)
		return TRUE;
	const DWORD room = index + 8;
	BYTE *const more = grab(room), *const more_on = grab(room);
	if (!more || !more_on) {
		release(more);
		release(more_on);
		return FALSE;
	}
	if (in->lamp_count) {
		memcpy(more, in->lamps, in->lamp_count);
		memcpy(more_on, in->lamps_on, in->lamp_count);
	}
	release(in->lamps);
	release(in->lamps_on);
	in->lamps = more;
	in->lamps_on = more_on;
	in->lamp_count = room;
	return TRUE;
}

void set_lamp(device *self, DWORD index, const D3DLIGHT7 *about)
{
	settings *const to = self->recording ? &self->recording->values : &self->now;
	if (!more_lamps(to, index) || (self->recording && !more_marks(&self->recording->held, index)))
		return;
	to->lamps[index].about = *about;
	to->lamps[index].set = TRUE;
	if (self->recording)
		self->recording->held.lamps[index] = TRUE;
	else if (drawing(self))
		send_lamp(self, index);
}
void set_lamp_on(device *self, DWORD index, BOOL on)
{
	settings *const to = self->recording ? &self->recording->values : &self->now;
	if (!more_lamps(to, index) || (self->recording && !more_marks(&self->recording->held, index)))
		return;
	/* One that nobody described shines white along the third axis. */
	if (!to->lamps[index].set && !self->recording) {
		to->lamps[index].about = (D3DLIGHT7){.dltType = D3DLIGHT_DIRECTIONAL, .dcvDiffuse = {{1}, {1}, {1}, {0}}, .dvDirection = {{0}, {0}, {1}}};
		to->lamps[index].set = TRUE;
	}
	to->lamps[index].on = on;
	if (self->recording)
		self->recording->held.lamps_on[index] = TRUE;
	else if (drawing(self))
		send_lamp(self, index);
}

void multiply(D3DMATRIX *out, const D3DMATRIX *left, const D3DMATRIX *right)
{
	const float *const a = (const float *)left, *const b = (const float *)right;
	float made[16];
	for (int row = 0; row < 4; ++row)
		for (int column = 0; column < 4; ++column)
			made[row * 4 + column] = a[row * 4] * b[column] + a[row * 4 + 1] * b[4 + column] + a[row * 4 + 2] * b[8 + column] + a[row * 4 + 3] * b[12 + column];
	memcpy(out, made, sizeof made);
}

/* ---- before drawing ---- */

static BOOL has_alpha(const surface *what)
{
	const DDPIXELFORMAT *const format = &what->about.ddpfPixelFormat;
	return (format->dwFlags & (DDPF_ALPHAPIXELS | DDPF_ALPHA)) != 0 || (format->dwFlags & DDPF_FOURCC && format->dwFourCC != MAKEFOURCC('D', 'X', 'T', '1'));
}

static void send_textures(device *self)
{
	settings *const now = &self->now;
	card *const on = self->owner->card;
	BOOL test = FALSE;
	for (DWORD stage = 0; stage < STAGES; ++stage) {
		surface *const from = now->textures[stage];
		const BOOL keyed = from && now->render[D3DRENDERSTATE_COLORKEYENABLE] && from->about.dwFlags & DDSD_CKSRCBLT;
		const DWORD *const set = now->stage[stage];
		image *const texture = from && set[D3DTSS_COLOROP] != D3DTOP_DISABLE ? texture_of(from, keyed) : NULL;
		card_texture(on, stage, texture);
		if (set[D3DTSS_COLOROP] == D3DTOP_DISABLE)
			break;
		DWORD color = set[D3DTSS_COLOROP], color_1 = set[D3DTSS_COLORARG1], alpha = set[D3DTSS_ALPHAOP], alpha_1 = set[D3DTSS_ALPHAARG1];
		if (!texture) {
			/* Without a texture the stage hands on what it was given. */
			if ((color_1 & D3DTA_SELECTMASK) == D3DTA_TEXTURE || (set[D3DTSS_COLORARG2] & D3DTA_SELECTMASK) == D3DTA_TEXTURE)
				color = D3DTOP_SELECTARG1, color_1 = D3DTA_CURRENT;
			if ((alpha_1 & D3DTA_SELECTMASK) == D3DTA_TEXTURE || (set[D3DTSS_ALPHAARG2] & D3DTA_SELECTMASK) == D3DTA_TEXTURE)
				alpha = D3DTOP_SELECTARG1, alpha_1 = D3DTA_CURRENT;
		} else if (!stage && !has_alpha(from) && self->version != DEVICE_7 && alpha == D3DTOP_SELECTARG1 && now->render[D3DRENDERSTATE_TEXTUREMAPBLEND] == D3DTBLEND_MODULATE) {
			/* The first versions take the alpha of the vertices where the texture has none. */
			alpha = keyed ? D3DTOP_MODULATE : D3DTOP_SELECTARG2;
		} else if (keyed && alpha != D3DTOP_SELECTARG1 && alpha != D3DTOP_MODULATE) {
			alpha = D3DTOP_MODULATE, alpha_1 = D3DTA_TEXTURE;
		}
		card_stage(on, stage, D3DTSS_COLOROP, color);
		card_stage(on, stage, D3DTSS_COLORARG1, color_1);
		card_stage(on, stage, D3DTSS_ALPHAOP, alpha);
		card_stage(on, stage, D3DTSS_ALPHAARG1, alpha_1);
		test |= keyed;
	}
	/* What the key makes transparent is not drawn. */
	test &= !now->render[D3DRENDERSTATE_ALPHATESTENABLE];
	card_state(on, D3DRENDERSTATE_ALPHATESTENABLE, test || now->render[D3DRENDERSTATE_ALPHATESTENABLE]);
	card_state(on, D3DRENDERSTATE_ALPHAFUNC, test ? D3DCMP_NOTEQUAL : now->render[D3DRENDERSTATE_ALPHAFUNC]);
	card_state(on, D3DRENDERSTATE_ALPHAREF, test ? 0 : now->render[D3DRENDERSTATE_ALPHAREF]);
}

BOOL use_device(device *self, BOOL lit)
{
	draw *const owner = self->owner;
	image *const target = target_of(self->target, FALSE);
	if (!target)
		return FALSE;
	card_target(owner->card, target, self->depth && !self->depth->emptied ? target_of(self->depth, FALSE) : NULL);
	if (owner->drawing != self) {
		owner->drawing = self;
		send_all(self);
	}
	send_textures(self);
	card_state(owner->card, D3DRENDERSTATE_LIGHTING, lit);
	/* The view follows the target, which the copies before may have changed. */
	send_view(self);
	return TRUE;
}

/* ---- blocks of states ---- */

static void drop_block(block *gone)
{
	drop_settings(&gone->values);
	release(gone->held.lamps);
	release(gone->held.lamps_on);
	release(gone);
}
void drop_blocks(device *self)
{
	if (self->recording)
		drop_block(self->recording);
	self->recording = NULL;
	while (self->blocks) {
		block *const gone = self->blocks;
		self->blocks = gone->next;
		drop_block(gone);
	}
}

static block *block_named(device *self, DWORD name)
{
	block *at = self->blocks;
	while (at && at->name != name)
		at = at->next;
	return at;
}
static DWORD add_block(device *self, block *made)
{
	made->name = ++self->block_names;
	made->next = self->blocks;
	self->blocks = made;
	return made->name;
}

HRESULT begin_block(device *self)
{
	if (self->recording)
		return D3DERR_INBEGINSTATEBLOCK;
	if (!(self->recording = grab(sizeof *self->recording)))
		return DDERR_OUTOFMEMORY;
	self->recording->values.by_face = self->now.by_face;
	return D3D_OK;
}
HRESULT end_block(device *self, DWORD *name)
{
	block *const made = self->recording;
	if (!name)
		return DDERR_INVALIDPARAMS;
	if (!made)
		return D3DERR_NOTINBEGINSTATEBLOCK;
	self->recording = NULL;
	*name = add_block(self, made);
	return D3D_OK;
}

static BOOL for_vertices(DWORD state)
{
	static const BYTE states[] = {D3DRENDERSTATE_SHADEMODE, D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_SPECULARENABLE, D3DRENDERSTATE_FOGENABLE, D3DRENDERSTATE_FOGCOLOR, D3DRENDERSTATE_FOGTABLEMODE, D3DRENDERSTATE_FOGTABLESTART,
		D3DRENDERSTATE_FOGTABLEEND, D3DRENDERSTATE_FOGTABLEDENSITY, D3DRENDERSTATE_RANGEFOGENABLE, D3DRENDERSTATE_CLIPPING, D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_AMBIENT, D3DRENDERSTATE_FOGVERTEXMODE,
		D3DRENDERSTATE_COLORVERTEX, D3DRENDERSTATE_LOCALVIEWER, D3DRENDERSTATE_NORMALIZENORMALS, D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, D3DRENDERSTATE_SPECULARMATERIALSOURCE, D3DRENDERSTATE_AMBIENTMATERIALSOURCE,
		D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, D3DRENDERSTATE_VERTEXBLEND, D3DRENDERSTATE_CLIPPLANEENABLE, D3DRENDERSTATE_EXTENTS};
	for (int at = 0; at < (int)ARRAYSIZE(states); ++at)
		if (states[at] == state)
			return TRUE;
	return FALSE;
}

HRESULT make_block(device *self, DWORD kind, DWORD *name)
{
	const BOOL all = kind == D3DSBT_ALL, vertex = all || kind == D3DSBT_VERTEXSTATE, pixel = all || kind == D3DSBT_PIXELSTATE;
	/* No kind at all makes a block that holds nothing. */
	if (!name || kind > D3DSBT_VERTEXSTATE)
		return DDERR_INVALIDPARAMS;
	if (self->recording)
		return D3DERR_INBEGINSTATEBLOCK;
	block *const made = grab(sizeof *made);
	if (!made)
		return DDERR_OUTOFMEMORY;
	made->values.by_face = self->now.by_face;
	for (DWORD state = 1; state < STATES; ++state)
		made->held.render[state] = for_vertices(state) ? vertex : pixel;
	for (DWORD stage = 0; stage < STAGES; ++stage) {
		made->held.textures[stage] = all;
		for (DWORD state = 1; state < STAGE_STATES; ++state)
			made->held.stage[stage][state] = state == D3DTSS_TEXCOORDINDEX || state == D3DTSS_TEXTURETRANSFORMFLAGS ? vertex || pixel : pixel;
	}
	memset(made->held.transforms, all, sizeof made->held.transforms);
	memset(made->held.planes, all, sizeof made->held.planes);
	made->held.view = made->held.material = all;
	if (vertex && self->now.lamp_count && more_marks(&made->held, self->now.lamp_count - 1))
		for (DWORD index = 0; index < self->now.lamp_count; ++index)
			made->held.lamps[index] = made->held.lamps_on[index] = self->now.lamps[index].set;
	*name = add_block(self, made);
	return capture_block(self, *name);
}

HRESULT capture_block(device *self, DWORD name)
{
	block *const to = block_named(self, name);
	const settings *const now = &self->now;
	if (self->recording)
		return D3DERR_INBEGINSTATEBLOCK;
	if (!to)
		return D3DERR_INVALIDSTATEBLOCK;
	for (DWORD state = 0; state < STATES; ++state)
		if (to->held.render[state])
			to->values.render[state] = now->render[state];
	for (DWORD stage = 0; stage < STAGES; ++stage) {
		if (to->held.textures[stage])
			replace_texture(&to->values, stage, now->textures[stage]);
		for (DWORD state = 0; state < STAGE_STATES; ++state)
			if (to->held.stage[stage][state])
				to->values.stage[stage][state] = now->stage[stage][state];
	}
	for (DWORD state = 0; state < TRANSFORMS; ++state)
		if (to->held.transforms[state])
			to->values.transforms[state] = now->transforms[state];
	if (to->held.view)
		to->values.view = now->view;
	if (to->held.material)
		to->values.material = now->material;
	for (DWORD index = 0; index < CLIP_PLANES; ++index)
		if (to->held.planes[index])
			memcpy(to->values.planes[index], now->planes[index], sizeof now->planes[index]);
	for (DWORD index = 0; index < to->held.lamp_count && index < now->lamp_count; ++index)
		if ((to->held.lamps[index] || to->held.lamps_on[index]) && more_lamps(&to->values, index))
			to->values.lamps[index] = now->lamps[index];
	return D3D_OK;
}

HRESULT apply_block(device *self, DWORD name)
{
	const block *const from = block_named(self, name);
	if (self->recording)
		return D3DERR_INBEGINSTATEBLOCK;
	/* One that is gone changes nothing, and Windows says no word of it. */
	if (!from)
		return D3D_OK;
	for (DWORD state = 0; state < STATES; ++state)
		if (from->held.render[state] && self->now.render[state] != from->values.render[state])
			set_render(self, state, from->values.render[state]);
	for (DWORD stage = 0; stage < STAGES; ++stage) {
		if (from->held.textures[stage])
			set_texture(self, stage, from->values.textures[stage]);
		for (DWORD state = 0; state < STAGE_STATES; ++state)
			if (state != D3DTSS_ADDRESS && from->held.stage[stage][state] && self->now.stage[stage][state] != from->values.stage[stage][state])
				set_stage(self, stage, state, from->values.stage[stage][state]);
	}
	for (DWORD state = 0; state < TRANSFORMS; ++state)
		if (from->held.transforms[state])
			set_transform(self, state, &from->values.transforms[state]);
	if (from->held.view)
		set_view(self, &from->values.view);
	if (from->held.material)
		set_material(self, &from->values.material);
	for (DWORD index = 0; index < CLIP_PLANES; ++index)
		if (from->held.planes[index])
			set_plane(self, index, from->values.planes[index]);
	for (DWORD index = 0; index < from->held.lamp_count && index < from->values.lamp_count; ++index) {
		if (from->held.lamps[index])
			set_lamp(self, index, &from->values.lamps[index].about);
		if (from->held.lamps_on[index])
			set_lamp_on(self, index, from->values.lamps[index].on);
	}
	return D3D_OK;
}

HRESULT delete_block(device *self, DWORD name)
{
	if (self->recording)
		return D3DERR_INBEGINSTATEBLOCK;
	for (block **at = &self->blocks; *at; at = &(*at)->next)
		if ((*at)->name == name) {
			block *const gone = *at;
			*at = gone->next;
			drop_block(gone);
			return D3D_OK;
		}
	return D3DERR_INVALIDSTATEBLOCK;
}
