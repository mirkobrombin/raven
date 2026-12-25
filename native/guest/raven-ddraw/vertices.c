/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Vertices: their sizes, the buffers programs keep them in, and the work of matrices and lights where the program wants the result. */
#include "direct3d.h"

/* Direct3D 7 gives each set of coordinates of a texture two bits: how many numbers it has. */
static int coordinates(DWORD format, int set)
{
	static const BYTE counts[] = {2, 3, 4, 1};
	return counts[format >> (16 + set * 2) & 3];
}
static int place_size(DWORD format)
{
	static const BYTE sizes[] = {0, 12, 16, 16, 20, 24, 28, 32};
	return sizes[(format & D3DFVF_POSITION_MASK) >> 1];
}
static int sets_of(DWORD format) { return min((format & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT, 8U); }

/* Where the parts of a vertex lie, or -1. */
typedef struct {
	int normal, diffuse, specular, coordinates, size;
} parts;

static parts parts_of(DWORD format)
{
	parts out = {-1, -1, -1, -1, place_size(format)};
	if (format & D3DFVF_NORMAL)
		out.normal = out.size, out.size += 12;
	if (format & D3DFVF_RESERVED1)
		out.size += 4;
	if (format & D3DFVF_DIFFUSE)
		out.diffuse = out.size, out.size += 4;
	if (format & D3DFVF_SPECULAR)
		out.specular = out.size, out.size += 4;
	for (int set = 0; set < sets_of(format); ++set) {
		if (!set)
			out.coordinates = out.size;
		out.size += coordinates(format, set) * 4;
	}
	return out;
}
DWORD vertex_size(DWORD format) { return parts_of(format).size; }

/* ---- drawing ---- */

HRESULT draw_vertices(device *self, DWORD kind, DWORD format, const void *vertices, DWORD count, const WORD *indices, DWORD index_count, BOOL lit)
{
	if (!vertices || !vertex_size(format) || kind < D3DPT_POINTLIST || kind > D3DPT_TRIANGLEFAN)
		return DDERR_INVALIDPARAMS;
	if (!count)
		return D3D_OK;
	if (self->target->emptied || self->target->lost)
		return DDERR_SURFACELOST;
	if ((format & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW || !(format & D3DFVF_NORMAL && self->version != DEVICE_7))
		lit = lit && self->version == DEVICE_7;
	if (!use_device(self, lit))
		return DDERR_GENERIC;
	const HRESULT status = card_draw(self->owner->card, kind, format, vertices, vertex_size(format), count, indices, index_count);
	drawn(self->target);
	return status;
}

/* Puts together vertices whose parts lie in arrays of their own. */
void *gather_vertices(DWORD format, const D3DDRAWPRIMITIVESTRIDEDDATA *from, DWORD count)
{
	const parts at = parts_of(format);
	BYTE *const out = grab((SIZE_T)count * at.size + 1);
	if (!out)
		return NULL;
	for (DWORD index = 0; index < count; ++index) {
		BYTE *const to = out + index * at.size;
		memcpy(to, (const BYTE *)from->position.lpvData + index * from->position.dwStride, place_size(format));
		if (at.normal >= 0)
			memcpy(to + at.normal, (const BYTE *)from->normal.lpvData + index * from->normal.dwStride, 12);
		if (at.diffuse >= 0)
			memcpy(to + at.diffuse, (const BYTE *)from->diffuse.lpvData + index * from->diffuse.dwStride, 4);
		if (at.specular >= 0)
			memcpy(to + at.specular, (const BYTE *)from->specular.lpvData + index * from->specular.dwStride, 4);
		int place = at.coordinates;
		for (int set = 0; set < sets_of(format); ++set) {
			const int size = coordinates(format, set) * 4;
			memcpy(to + place, (const BYTE *)from->textureCoords[set].lpvData + index * from->textureCoords[set].dwStride, size);
			place += size;
		}
	}
	return out;
}

/* ---- matrices and lights ---- */

typedef struct { float x, y, z; } vector;

static float dot(vector a, vector b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static vector minus(vector a, vector b) { return (vector){a.x - b.x, a.y - b.y, a.z - b.z}; }
static float root(float value)
{
	__asm__("fsqrt" : "+t"(value));
	return value;
}
static vector unit(vector a)
{
	const float length = root(dot(a, a));
	return length > 0 ? (vector){a.x / length, a.y / length, a.z / length} : a;
}
static vector turn(const D3DMATRIX *by, vector a)
{
	const float *const m = (const float *)by;
	return (vector){a.x * m[0] + a.y * m[4] + a.z * m[8], a.x * m[1] + a.y * m[5] + a.z * m[9], a.x * m[2] + a.y * m[6] + a.z * m[10]};
}
static vector move(const D3DMATRIX *by, vector a)
{
	const float *const m = (const float *)by;
	const vector turned = turn(by, a);
	return (vector){turned.x + m[12], turned.y + m[13], turned.z + m[14]};
}
/* A base to a power, by squares for the whole part and roots for the rest. */
static float power(float base, float exponent)
{
	float out = 1;
	int whole_part = (int)exponent;
	float rest = exponent - whole_part;
	if (base <= 0)
		return exponent > 0 ? 0 : 1;
	for (float square = base; whole_part > 0; whole_part >>= 1, square *= square)
		if (whole_part & 1)
			out *= square;
	float half = root(base);
	for (int step = 0; step < 12 && rest > 0; ++step, half = root(half)) {
		rest *= 2;
		if (rest >= 1)
			out *= half, rest -= 1;
	}
	return out;
}

typedef struct { float red, green, blue, alpha; } paint;

static paint paint_of(const D3DCOLORVALUE *from) { return *(const paint *)from; }
static paint paint_of_number(DWORD color) { return (paint){(color >> 16 & 255) / 255.0f, (color >> 8 & 255) / 255.0f, (color & 255) / 255.0f, (color >> 24) / 255.0f}; }
static void add(paint *to, paint what, paint with, float much)
{
	to->red += what.red * with.red * much;
	to->green += what.green * with.green * much;
	to->blue += what.blue * with.blue * much;
}
static DWORD byte_of(float value) { return value <= 0 ? 0 : value >= 1 ? 255 : (DWORD)(value * 255 + 0.5f); }
static DWORD number_of(paint from) { return byte_of(from.alpha) << 24 | byte_of(from.red) << 16 | byte_of(from.green) << 8 | byte_of(from.blue); }

static void light_vertex(const device *self, vector place, vector normal, paint diffuse, paint special, paint ambient, lit_vertex *out)
{
	const settings *const now = &self->now;
	paint lit = paint_of(&now->material.emissive), shine = {0, 0, 0, 0};
	add(&lit, ambient, paint_of_number(now->render[D3DRENDERSTATE_AMBIENT]), 1);
	for (DWORD index = 0; index < now->lamp_count; ++index) {
		const D3DLIGHT7 *const lamp = &now->lamps[index].about;
		if (!now->lamps[index].set || !now->lamps[index].on)
			continue;
		const vector lies = move(&now->transforms[D3DTRANSFORMSTATE_VIEW], *(const vector *)&lamp->dvPosition);
		const vector shines = unit(turn(&now->transforms[D3DTRANSFORMSTATE_VIEW], *(const vector *)&lamp->dvDirection));
		vector towards = {-shines.x, -shines.y, -shines.z};
		float much = 1;
		if (lamp->dltType != D3DLIGHT_DIRECTIONAL) {
			const vector way = minus(lies, place);
			const float distance = root(dot(way, way));
			if (lamp->dltType != D3DLIGHT_PARALLELPOINT && distance > lamp->dvRange)
				continue;
			towards = unit(way);
			const float fades = lamp->dvAttenuation0 + distance * (lamp->dvAttenuation1 + distance * lamp->dvAttenuation2);
			if (lamp->dltType != D3DLIGHT_PARALLELPOINT && fades > 0)
				much = 1 / fades;
			if (lamp->dltType == D3DLIGHT_SPOT) {
				/* The angles are compared as cosines of their halves, near enough by the first terms. */
				const float inner = lamp->dvTheta / 2, outer = lamp->dvPhi / 2, straight = -dot(towards, shines);
				const float most = 1 - inner * inner / 2 + inner * inner * inner * inner / 24, least = 1 - outer * outer / 2 + outer * outer * outer * outer / 24;
				if (straight <= least)
					continue;
				if (straight < most)
					much *= power((straight - least) / (most - least), lamp->dvFalloff);
			}
		}
		add(&lit, ambient, paint_of(&lamp->dcvAmbient), much);
		const float faces = dot(normal, towards);
		if (faces <= 0)
			continue;
		add(&lit, diffuse, paint_of(&lamp->dcvDiffuse), much * faces);
		if (now->render[D3DRENDERSTATE_SPECULARENABLE] && now->material.power > 0) {
			const vector eye = now->render[D3DRENDERSTATE_LOCALVIEWER] ? unit((vector){-place.x, -place.y, -place.z}) : (vector){0, 0, -1};
			const float half = dot(normal, unit((vector){eye.x + towards.x, eye.y + towards.y, eye.z + towards.z}));
			if (half > 0)
				add(&shine, special, paint_of(&lamp->dcvSpecular), much * power(half, now->material.power));
		}
	}
	lit.alpha = diffuse.alpha;
	out->diffuse = number_of(lit);
	out->specular = number_of(shine);
}

static paint source_of(const settings *now, DWORD state, const D3DCOLORVALUE *material, const DWORD *diffuse, const DWORD *specular)
{
	const DWORD from = now->render[D3DRENDERSTATE_COLORVERTEX] ? now->render[state] : D3DMCS_MATERIAL;
	return from == D3DMCS_COLOR1 && diffuse ? paint_of_number(*diffuse) : from == D3DMCS_COLOR2 && specular ? paint_of_number(*specular) : paint_of(material);
}

void work_vertices(device *self, int what, DWORD format, const BYTE *from, DWORD count, lit_vertex *out)
{
	const settings *const now = &self->now;
	const parts at = parts_of(format);
	D3DMATRIX seen, shown, volume;
	multiply(&seen, &now->transforms[D3DTRANSFORMSTATE_WORLD], &now->transforms[D3DTRANSFORMSTATE_VIEW]);
	shown = now->transforms[D3DTRANSFORMSTATE_PROJECTION];
	if (self->current) {
		view_volume(self->current, &volume);
		multiply(&shown, &shown, &volume);
	}
	multiply(&shown, &seen, &shown);
	const float *const m = (const float *)&shown;
	for (DWORD index = 0; index < count; ++index, from += at.size) {
		lit_vertex *const to = out + index;
		const vector place = *(const vector *)from;
		const DWORD *const diffuse = at.diffuse >= 0 ? (const DWORD *)(from + at.diffuse) : NULL, *const specular = at.specular >= 0 ? (const DWORD *)(from + at.specular) : NULL;
		const float *const coordinate = at.coordinates >= 0 ? (const float *)(from + at.coordinates) : NULL;
		to->x = place.x * m[0] + place.y * m[4] + place.z * m[8] + m[12];
		to->y = place.x * m[1] + place.y * m[5] + place.z * m[9] + m[13];
		to->z = place.x * m[2] + place.y * m[6] + place.z * m[10] + m[14];
		to->w = place.x * m[3] + place.y * m[7] + place.z * m[11] + m[15];
		to->u = coordinate ? coordinate[0] : 0;
		to->v = coordinate ? coordinate[1] : 0;
		if (what & WORK_LIGHT && at.normal >= 0) {
			vector normal = turn(&seen, *(const vector *)(from + at.normal));
			if (now->render[D3DRENDERSTATE_NORMALIZENORMALS] || self->version != DEVICE_7)
				normal = unit(normal);
			light_vertex(self, move(&seen, place), normal, source_of(now, D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, &now->material.diffuse, diffuse, specular),
				source_of(now, D3DRENDERSTATE_SPECULARMATERIALSOURCE, &now->material.specular, diffuse, specular), source_of(now, D3DRENDERSTATE_AMBIENTMATERIALSOURCE, &now->material.ambient, diffuse, specular), to);
		} else {
			to->diffuse = diffuse ? *diffuse : ~0U;
			to->specular = specular ? *specular : 0;
		}
	}
}

DWORD clip_flags(const lit_vertex *from)
{
	return (from->x < -from->w ? D3DCLIP_LEFT : 0) | (from->x > from->w ? D3DCLIP_RIGHT : 0) | (from->y > from->w ? D3DCLIP_TOP : 0) | (from->y < -from->w ? D3DCLIP_BOTTOM : 0) | (from->z < 0 ? D3DCLIP_FRONT : 0) |
		(from->z > from->w ? D3DCLIP_BACK : 0);
}

void place_vertex(const device *self, const lit_vertex *from, float *out)
{
	const D3DVIEWPORT7 *const view = &self->now.view;
	const float near_one = from->w ? 1 / from->w : 1;
	out[0] = view->dwX + (from->x * near_one + 1) * view->dwWidth / 2;
	out[1] = view->dwY + (1 - from->y * near_one) * view->dwHeight / 2;
	out[2] = view->dvMinZ + from->z * near_one * (view->dvMaxZ - view->dvMinZ);
	out[3] = near_one;
}

/* ---- buffers ---- */

vertex_buffer *buffer_of(void *from) { return from ? ((face *)from)->owner : NULL; }
static int version_of(void *from) { return ((face *)from)->version; }

static HRESULT WINAPI buffer_query(IDirect3DVertexBuffer7 *self, REFIID iid, void **out)
{
	static const IID *const versions[] = {&IID_IDirect3DVertexBuffer, &IID_IDirect3DVertexBuffer7};
	const int version = version_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, versions[version]) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&buffer_of(self)->held);
	return S_OK;
}
static ULONG WINAPI buffer_reference(IDirect3DVertexBuffer7 *self) { return InterlockedIncrement(&buffer_of(self)->held); }
static ULONG WINAPI buffer_release(IDirect3DVertexBuffer7 *self)
{
	vertex_buffer *const gone = buffer_of(self);
	const LONG left = InterlockedDecrement(&gone->held);
	if (!left) {
		release(gone->bytes);
		release(gone);
	}
	return left;
}
static HRESULT WINAPI buffer_lock(IDirect3DVertexBuffer7 *self, DWORD flags, void **out, DWORD *size)
{
	vertex_buffer *const from = buffer_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	if (from->about.dwCaps & D3DVBCAPS_OPTIMIZED)
		return D3DERR_VERTEXBUFFEROPTIMIZED;
	InterlockedIncrement(&from->locked);
	*out = from->bytes;
	if (size)
		*size = from->size;
	return D3D_OK;
}
static HRESULT WINAPI buffer_unlock(IDirect3DVertexBuffer7 *self)
{
	vertex_buffer *const from = buffer_of(self);
	if (from->locked)
		InterlockedDecrement(&from->locked);
	return D3D_OK;
}

/* Writes the vertices as the buffer has them: on the screen when it is of places already transformed. */
static HRESULT process(vertex_buffer *to, DWORD what, DWORD first, DWORD count, const BYTE *from, DWORD format, device *with)
{
	const parts at = parts_of(to->about.dwFVF), was = parts_of(format);
	/* Windows takes work it does not do for done. */
	if (with && (!(what & D3DVOP_TRANSFORM) || (to->about.dwFVF & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW))
		return D3D_OK;
	if (!with || first > to->about.dwNumVertices || count > to->about.dwNumVertices - first)
		return DDERR_INVALIDPARAMS;
	lit_vertex *const worked = grab(count * sizeof *worked + 1);
	if (!worked)
		return DDERR_OUTOFMEMORY;
	work_vertices(with, what & D3DVOP_LIGHT ? WORK_TRANSFORM | WORK_LIGHT : WORK_TRANSFORM, format, from, count, worked);
	for (DWORD index = 0; index < count; ++index) {
		BYTE *const out = to->bytes + (first + index) * at.size;
		place_vertex(with, worked + index, (float *)out);
		if (at.diffuse >= 0)
			*(DWORD *)(out + at.diffuse) = worked[index].diffuse;
		if (at.specular >= 0)
			*(DWORD *)(out + at.specular) = worked[index].specular;
		/* The coordinates of the textures go over as they are. */
		if (at.coordinates >= 0) {
			memset(out + at.coordinates, 0, at.size - at.coordinates);
			if (was.coordinates >= 0)
				memcpy(out + at.coordinates, from + index * was.size + was.coordinates, min(at.size - at.coordinates, was.size - was.coordinates));
		}
	}
	release(worked);
	return D3D_OK;
}

static HRESULT WINAPI buffer_process(IDirect3DVertexBuffer7 *self, DWORD what, DWORD first, DWORD count, IDirect3DVertexBuffer7 *source, DWORD source_first, IDirect3DDevice7 *with, DWORD flags)
{
	vertex_buffer *const from = buffer_of(source);
	if (!from || source_first > from->about.dwNumVertices || count > from->about.dwNumVertices - source_first)
		return DDERR_INVALIDPARAMS;
	ENTER;
	ANSWER(process(buffer_of(self), what, first, count, from->bytes + source_first * vertex_size(from->about.dwFVF), from->about.dwFVF, with ? ((face *)with)->owner : NULL));
}
static HRESULT WINAPI buffer_process_strided(IDirect3DVertexBuffer7 *self, DWORD what, DWORD first, DWORD count, D3DDRAWPRIMITIVESTRIDEDDATA *source, DWORD format, IDirect3DDevice7 *with, DWORD flags)
{
	if (!source)
		return DDERR_INVALIDPARAMS;
	void *const gathered = gather_vertices(format, source, count);
	if (!gathered)
		return DDERR_OUTOFMEMORY;
	ENTER;
	const HRESULT status = process(buffer_of(self), what, first, count, gathered, format, with ? ((face *)with)->owner : NULL);
	release(gathered);
	ANSWER(status);
}
static HRESULT WINAPI buffer_describe(IDirect3DVertexBuffer7 *self, D3DVERTEXBUFFERDESC *out)
{
	if (!out || out->dwSize != sizeof *out)
		return DDERR_INVALIDPARAMS;
	*out = buffer_of(self)->about;
	return D3D_OK;
}
static HRESULT WINAPI buffer_optimize(IDirect3DVertexBuffer7 *self, IDirect3DDevice7 *with, DWORD flags)
{
	vertex_buffer *const from = buffer_of(self);
	if (from->locked)
		return D3DERR_VERTEXBUFFERLOCKED;
	if (from->about.dwCaps & D3DVBCAPS_OPTIMIZED)
		return D3DERR_VERTEXBUFFEROPTIMIZED;
	from->about.dwCaps |= D3DVBCAPS_OPTIMIZED;
	return D3D_OK;
}

static const IDirect3DVertexBuffer7Vtbl buffer_table = {buffer_query, buffer_reference, buffer_release, buffer_lock, buffer_unlock, buffer_process, buffer_describe, buffer_optimize, buffer_process_strided};

HRESULT make_buffer(draw *owner, const D3DVERTEXBUFFERDESC *about, int version, void **out)
{
	if (!about || !out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	const DWORD size = vertex_size(about->dwFVF);
	if (about->dwSize != sizeof *about || !size || !about->dwNumVertices || about->dwNumVertices > D3DMAXNUMVERTICES)
		return DDERR_INVALIDPARAMS;
	vertex_buffer *const made = grab(sizeof *made);
	if (!made || !(made->bytes = grab(about->dwNumVertices * size))) {
		release(made);
		return DDERR_OUTOFMEMORY;
	}
	for (int at = 0; at < 2; ++at)
		made->faces[at] = (face){&buffer_table, made, 0, at};
	made->held = 1;
	made->owner = owner;
	made->about = *about;
	made->size = about->dwNumVertices * size;
	*out = &made->faces[version == DEVICE_7];
	return D3D_OK;
}
