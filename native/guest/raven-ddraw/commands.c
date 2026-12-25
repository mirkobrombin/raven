/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The buffers of commands the first version draws from: vertices, and instructions that work on them, set states and draw. */
#include "direct3d.h"

typedef struct {
	face face;
	device *on;
	DWORD size, caps;
	BYTE *bytes;
	/* The memory is this object's and not the program's. */
	BOOL owned, locked;
	D3DEXECUTEDATA about;
} commands;

/* A vertex after it was worked on. One the program had already placed is drawn where it says. */
typedef struct {
	lit_vertex lit;
	BOOL placed;
} worked;

typedef struct { float x, y, z, w; DWORD diffuse, specular; float u, v; } placed_vertex;

typedef struct {
	device *on;
	const commands *from;
	worked *vertices;
	DWORD count, kind;
	placed_vertex *out;
	DWORD made, room;
} run;

static commands *commands_of(void *from) { return ((face *)from)->owner; }

/* ---- the object ---- */

static HRESULT WINAPI commands_query(void *self, REFIID iid, void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDirect3DExecuteBuffer) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&((face *)self)->held);
	return S_OK;
}
static ULONG WINAPI commands_reference(void *self) { return InterlockedIncrement(&((face *)self)->held); }
static ULONG WINAPI commands_release(void *self)
{
	commands *const gone = commands_of(self);
	const LONG left = InterlockedDecrement(&gone->face.held);
	if (!left) {
		if (gone->owned)
			release(gone->bytes);
		release(gone);
	}
	return left;
}
static HRESULT WINAPI commands_initialize(void *self, IDirect3DDevice *on, D3DEXECUTEBUFFERDESC *about) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI commands_lock(void *self, D3DEXECUTEBUFFERDESC *out)
{
	commands *const from = commands_of(self);
	if (!out || out->dwSize != sizeof *out)
		return DDERR_INVALIDPARAMS;
	if (from->locked)
		return D3DERR_EXECUTE_LOCKED;
	*out = (D3DEXECUTEBUFFERDESC){sizeof *out, D3DDEB_LPDATA, from->caps, from->size, from->bytes};
	from->locked = TRUE;
	return D3D_OK;
}
static HRESULT WINAPI commands_unlock(void *self)
{
	commands *const from = commands_of(self);
	if (!from->locked)
		return D3DERR_EXECUTE_NOT_LOCKED;
	from->locked = FALSE;
	return D3D_OK;
}
static HRESULT WINAPI commands_set(void *self, D3DEXECUTEDATA *about)
{
	if (!about || about->dwSize != sizeof *about)
		return DDERR_INVALIDPARAMS;
	commands_of(self)->about = *about;
	return D3D_OK;
}
static HRESULT WINAPI commands_get(void *self, D3DEXECUTEDATA *out)
{
	if (!out || out->dwSize != sizeof *out)
		return DDERR_INVALIDPARAMS;
	*out = commands_of(self)->about;
	out->dwSize = sizeof *out;
	return D3D_OK;
}
static HRESULT WINAPI commands_validate(void *self, DWORD *offset, LPD3DVALIDATECALLBACK tell, void *context, DWORD reserved) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI commands_optimize(void *self, DWORD flags) { return DDERR_UNSUPPORTED; }

#define ANY (void *)
static const IDirect3DExecuteBufferVtbl commands_table = {ANY commands_query, ANY commands_reference, ANY commands_release, ANY commands_initialize, ANY commands_lock, ANY commands_unlock, ANY commands_set, ANY commands_get,
	ANY commands_validate, ANY commands_optimize};

HRESULT make_commands(device *self, D3DEXECUTEBUFFERDESC *about, void **out)
{
	if (!about || !out || about->dwSize != sizeof *about || !(about->dwFlags & D3DDEB_BUFSIZE) || !about->dwBufferSize)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	commands *const made = grab(sizeof *made);
	if (!made)
		return DDERR_OUTOFMEMORY;
	made->owned = !(about->dwFlags & D3DDEB_LPDATA) || !about->lpData;
	made->bytes = made->owned ? grab(about->dwBufferSize) : about->lpData;
	if (!made->bytes) {
		release(made);
		return DDERR_OUTOFMEMORY;
	}
	made->face = (face){&commands_table, made, 1, 0};
	made->on = self;
	made->size = about->dwBufferSize;
	made->caps = about->dwFlags & D3DDEB_CAPS ? about->dwCaps : 0;
	made->about.dwSize = sizeof made->about;
	*out = &made->face;
	return D3D_OK;
}

/* ---- cutting off what lies before the eye or too far ---- */

static DWORD between(DWORD a, DWORD b, float much)
{
	DWORD out = 0;
	for (int shift = 0; shift < 32; shift += 8) {
		const float from = (float)(a >> shift & 255), to = (float)(b >> shift & 255);
		out |= (DWORD)(from + (to - from) * much + 0.5f) << shift;
	}
	return out;
}
static lit_vertex cross(const lit_vertex *a, const lit_vertex *b, float much)
{
	return (lit_vertex){a->x + (b->x - a->x) * much, a->y + (b->y - a->y) * much, a->z + (b->z - a->z) * much, a->w + (b->w - a->w) * much, between(a->diffuse, b->diffuse, much),
		between(a->specular, b->specular, much), a->u + (b->u - a->u) * much, a->v + (b->v - a->v) * much};
}
static float beside(const lit_vertex *from, BOOL far_side) { return far_side ? from->w - from->z : from->z; }

/* Cuts a figure with one plane; a closed one goes back to its first corner. */
static int cut(const lit_vertex *in, int count, BOOL closed, BOOL far_side, lit_vertex *out)
{
	int made = 0;
	for (int at = 0; at < count; ++at) {
		const lit_vertex *const here = in + at, *const next = in + (at + 1) % count;
		const float a = beside(here, far_side), b = beside(next, far_side);
		if (a >= 0)
			out[made++] = *here;
		if ((closed || at + 1 < count) && (a >= 0) != (b >= 0))
			out[made++] = cross(here, next, a / (a - b));
	}
	return made;
}

static void put(run *self, const lit_vertex *from, BOOL placed)
{
	if (self->made == self->room) {
		const DWORD room = self->room ? self->room * 2 : 1024;
		placed_vertex *const more = grab(room * sizeof *more);
		if (!more)
			return;
		if (self->made)
			memcpy(more, self->out, self->made * sizeof *more);
		release(self->out);
		self->out = more;
		self->room = room;
	}
	placed_vertex *const to = self->out + self->made++;
	*to = (placed_vertex){from->x, from->y, from->z, from->w, from->diffuse, from->specular, from->u, from->v};
	if (!placed)
		place_vertex(self->on, from, &to->x);
}

static void put_figure(run *self, const DWORD *corners, int count)
{
	lit_vertex first[8], second[8];
	BOOL placed = FALSE;
	for (int at = 0; at < count; ++at) {
		if (corners[at] >= self->count)
			return;
		first[at] = self->vertices[corners[at]].lit;
		placed |= self->vertices[corners[at]].placed;
	}
	int left = count;
	if (!placed) {
		left = cut(first, left, count == 3, FALSE, second);
		left = left ? cut(second, left, count == 3, TRUE, first) : 0;
	}
	if (count < 3) {
		if (left == count)
			for (int at = 0; at < left; ++at)
				put(self, first + at, placed);
		return;
	}
	for (int at = 2; at < left; ++at) {
		put(self, first, placed);
		put(self, first + at - 1, placed);
		put(self, first + at, placed);
	}
}

static HRESULT draw_made(run *self, DWORD kind)
{
	const DWORD made = self->made;
	self->made = 0;
	return made ? draw_vertices(self->on, kind, D3DFVF_TLVERTEX, self->out, made, NULL, 0, FALSE) : D3D_OK;
}

/* ---- running ---- */

static void work(run *self, D3DSTATUS *status, const D3DPROCESSVERTICES *what)
{
	static const DWORD formats[] = {D3DFVF_VERTEX, D3DFVF_LVERTEX, D3DFVF_TLVERTEX};
	const DWORD operation = what->dwFlags & D3DPROCESSVERTICES_OPMASK, offset = self->from->about.dwVertexOffset;
	if (operation > D3DPROCESSVERTICES_COPY || what->wDest > self->count || what->dwCount > self->count - what->wDest || offset > self->from->size || what->wStart + (ULONGLONG)what->dwCount > (self->from->size - offset) / 32)
		return;
	const BYTE *const from = self->from->bytes + offset + what->wStart * 32;
	worked *const to = self->vertices + what->wDest;
	if (operation == D3DPROCESSVERTICES_COPY) {
		/* Vertices the program has placed: they have the layout this file draws in. */
		for (DWORD index = 0; index < what->dwCount; ++index) {
			memcpy(&to[index].lit, from + index * 32, 32);
			to[index].placed = TRUE;
		}
		return;
	}
	lit_vertex *const lit = grab(what->dwCount * sizeof *lit + 1);
	if (!lit)
		return;
	/* Without a material there is nothing the lights could fall on. */
	work_vertices(self->on, operation == D3DPROCESSVERTICES_TRANSFORMLIGHT && self->on->material ? WORK_TRANSFORM | WORK_LIGHT : WORK_TRANSFORM, formats[operation], from, what->dwCount, lit);
	DWORD any = 0, all = ~0U;
	for (DWORD index = 0; index < what->dwCount; ++index) {
		to[index] = (worked){lit[index], FALSE};
		const DWORD clip = clip_flags(lit + index);
		any |= clip;
		all &= clip;
		if (what->dwFlags & D3DPROCESSVERTICES_UPDATEEXTENTS && !clip) {
			float place[4];
			place_vertex(self->on, lit + index, place);
			status->drExtent.x1 = min(status->drExtent.x1, (LONG)place[0]);
			status->drExtent.y1 = min(status->drExtent.y1, (LONG)place[1]);
			status->drExtent.x2 = max(status->drExtent.x2, (LONG)place[0]);
			status->drExtent.y2 = max(status->drExtent.y2, (LONG)place[1]);
		}
	}
	if (what->dwCount)
		status->dwStatus = (status->dwStatus | any) & ~(D3DSTATUS_CLIPINTERSECTIONALL & ~(all << 12));
	release(lit);
}

static HRESULT figure(run *self, DWORD kind, const BYTE *argument, DWORD size, DWORD count)
{
	for (DWORD index = 0; index < count; ++index, argument += size) {
		const WORD *const words = (const WORD *)argument;
		if (kind == D3DPT_TRIANGLELIST) {
			put_figure(self, (const DWORD[]){words[0], words[1], words[2]}, 3);
		} else if (kind == D3DPT_LINELIST) {
			put_figure(self, (const DWORD[]){words[0], words[1]}, 2);
		} else {
			for (DWORD point = 0; point < words[0]; ++point)
				put_figure(self, (const DWORD[]){words[1] + point}, 1);
		}
	}
	return draw_made(self, kind);
}

/* Sets the matrix of a number as one of the states' transforms, and once more for those that already have it. */
static void use_matrix(device *self, DWORD name)
{
	const D3DMATRIX *const from = named_object(name, NAMED_MATRIX);
	for (DWORD state = 1; from && state < TRANSFORMS; ++state)
		if (self->matrices[state] == name)
			set_transform(self, state, from);
}

static void one(run *self, D3DSTATUS *status, BYTE operation, const BYTE *argument)
{
	device *const on = self->on;
	const DWORD *const words = (const DWORD *)argument;
	switch (operation) {
	case D3DOP_MATRIXLOAD: {
		D3DMATRIX *const to = named_object(words[0], NAMED_MATRIX), *const from = named_object(words[1], NAMED_MATRIX);
		if (to && from) {
			*to = *from;
			use_matrix(on, words[0]);
		}
		break;
	}
	case D3DOP_MATRIXMULTIPLY: {
		D3DMATRIX *const to = named_object(words[0], NAMED_MATRIX), *const left = named_object(words[1], NAMED_MATRIX), *const right = named_object(words[2], NAMED_MATRIX);
		if (to && left && right) {
			multiply(to, left, right);
			use_matrix(on, words[0]);
		}
		break;
	}
	case D3DOP_STATETRANSFORM:
		if (words[0] && words[0] < TRANSFORMS) {
			on->matrices[words[0]] = words[1];
			use_matrix(on, words[1]);
		}
		break;
	case D3DOP_STATELIGHT: apply_light_state(on, words[0], words[1]); break;
	case D3DOP_STATERENDER: set_render(on, words[0], words[1]); break;
	case D3DOP_PROCESSVERTICES: work(self, status, (const D3DPROCESSVERTICES *)argument); break;
	case D3DOP_TEXTURELOAD: {
		surface *const to = named_object(words[0], NAMED_TEXTURE), *const from = named_object(words[1], NAMED_TEXTURE);
		if (to && from)
			load_texture(to, from);
		break;
	}
	case D3DOP_SETSTATUS: {
		const D3DSTATUS *const set = (const D3DSTATUS *)argument;
		if (set->dwFlags & D3DSETSTATUS_STATUS)
			status->dwStatus = set->dwStatus;
		if (set->dwFlags & D3DSETSTATUS_EXTENTS)
			status->drExtent = set->drExtent;
		break;
	}
	default: break;
	}
}

/* The bytes each instruction reads of one of its arguments. */
static DWORD needed(BYTE operation)
{
	static const BYTE sizes[] = {0, 4, 4, 8, 8, 12, 8, 8, 8, 16, 8, 0, 16, 4, 24};
	return operation < ARRAYSIZE(sizes) ? sizes[operation] : 0;
}

HRESULT run_commands(device *self, void *buffer, view *with)
{
	commands *const from = commands_of(buffer);
	if (from->locked)
		return D3DERR_EXECUTE_LOCKED;
	run now = {.on = self, .from = from, .count = 65536};
	/* Vertices may be put beyond those the program counted, up to what a number of 16 bits reaches. */
	if (!(now.vertices = grab((SIZE_T)now.count * sizeof *now.vertices)))
		return DDERR_OUTOFMEMORY;
	view *const before = self->current;
	if (before != with)
		use_view(self, with);
	DWORD at = min(from->about.dwInstructionOffset, from->size);
	const DWORD end = from->about.dwInstructionLength ? min(from->size, at + (ULONGLONG)from->about.dwInstructionLength) : from->size;
	HRESULT status = D3D_OK;
	while (at + sizeof(D3DINSTRUCTION) <= end) {
		const D3DINSTRUCTION *const instruction = (const D3DINSTRUCTION *)(from->bytes + at);
		const DWORD start = at, size = instruction->bSize, count = instruction->wCount;
		const BYTE operation = instruction->bOpcode, *argument = from->bytes + at + sizeof *instruction;
		at += sizeof *instruction;
		if (operation == D3DOP_EXIT || size * (ULONGLONG)count > end - at || size < needed(operation))
			break;
		at += size * count;
		if (operation >= D3DOP_POINT && operation <= D3DOP_TRIANGLE) {
			const HRESULT drawn_status = figure(&now, operation == D3DOP_TRIANGLE ? D3DPT_TRIANGLELIST : operation, argument, size, count);
			if (FAILED(drawn_status))
				status = drawn_status;
		} else if (operation == D3DOP_BRANCHFORWARD) {
			for (DWORD index = 0; index < count; ++index) {
				const D3DBRANCH *const branch = (const D3DBRANCH *)(argument + index * size);
				if (((from->about.dsStatus.dwStatus & branch->dwMask) == branch->dwValue) == !branch->bNegate) {
					/* Always forward, so that the commands come to an end; none means leaving. */
					at = branch->dwOffset >= sizeof *instruction && branch->dwOffset < end - start ? start + branch->dwOffset : end;
					break;
				}
			}
		} else {
			for (DWORD index = 0; index < count; ++index)
				one(&now, &from->about.dsStatus, operation, argument + index * size);
		}
	}
	if (before && before != with)
		use_view(self, before);
	release(now.vertices);
	release(now.out);
	return status;
}
