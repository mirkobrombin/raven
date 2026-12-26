/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Quaternions, whose product applies the first one first, and the stack of matrices. */
#include "d3dx.h"

static float dot(const D3DXQUATERNION *a, const D3DXQUATERNION *b)
{
	return a->x * b->x + a->y * b->y + a->z * b->z + a->w * b->w;
}

static D3DXQUATERNION scaled(const D3DXQUATERNION *q, float by)
{
	const D3DXQUATERNION out = {q->x * by, q->y * by, q->z * by, q->w * by};
	return out;
}

static D3DXQUATERNION sum(const D3DXQUATERNION *a, const D3DXQUATERNION *b)
{
	const D3DXQUATERNION out = {a->x + b->x, a->y + b->y, a->z + b->z, a->w + b->w};
	return out;
}

D3DXQUATERNION *WINAPI D3DXQuaternionMultiply(D3DXQUATERNION *out, const D3DXQUATERNION *first, const D3DXQUATERNION *second)
{
	const D3DXQUATERNION a = *second, b = *first;
	out->x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
	out->y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
	out->z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
	out->w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
	return out;
}

D3DXQUATERNION *WINAPI D3DXQuaternionNormalize(D3DXQUATERNION *out, const D3DXQUATERNION *q)
{
	const float length = root(dot(q, q));
	*out = scaled(q, length ? 1 / length : 0);
	return out;
}

D3DXQUATERNION *WINAPI D3DXQuaternionInverse(D3DXQUATERNION *out, const D3DXQUATERNION *q)
{
	const float square = dot(q, q), by = square ? 1 / square : 0;
	const D3DXQUATERNION made = {-q->x * by, -q->y * by, -q->z * by, q->w * by};
	*out = made;
	return out;
}

/* The logarithm of a quaternion of length one, and back. */
D3DXQUATERNION *WINAPI D3DXQuaternionLn(D3DXQUATERNION *out, const D3DXQUATERNION *q)
{
	const float by = q->w >= 1 || q->w <= -1 ? 1 : (float)(acos(q->w) / sqrt(1 - (double)q->w * q->w));
	const D3DXQUATERNION made = {q->x * by, q->y * by, q->z * by, 0};
	*out = made;
	return out;
}

D3DXQUATERNION *WINAPI D3DXQuaternionExp(D3DXQUATERNION *out, const D3DXQUATERNION *q)
{
	const float length = root(q->x * q->x + q->y * q->y + q->z * q->z), by = length ? sine(length) / length : 0;
	const D3DXQUATERNION made = {q->x * by, q->y * by, q->z * by, cosine(length)};
	*out = made;
	return out;
}

D3DXQUATERNION *WINAPI D3DXQuaternionRotationAxis(D3DXQUATERNION *out, const D3DXVECTOR3 *axis, FLOAT angle)
{
	D3DXVECTOR3 unit;
	D3DXVec3Normalize(&unit, axis);
	const float by = sine(angle / 2);
	out->x = unit.x * by;
	out->y = unit.y * by;
	out->z = unit.z * by;
	out->w = cosine(angle / 2);
	return out;
}

void WINAPI D3DXQuaternionToAxisAngle(const D3DXQUATERNION *q, D3DXVECTOR3 *axis, FLOAT *angle)
{
	if (axis) {
		axis->x = q->x;
		axis->y = q->y;
		axis->z = q->z;
	}
	if (angle)
		*angle = (float)(2 * acos(q->w));
}

D3DXQUATERNION *WINAPI D3DXQuaternionRotationMatrix(D3DXQUATERNION *out, const D3DXMATRIX *matrix)
{
	const float trace = matrix->m[0][0] + matrix->m[1][1] + matrix->m[2][2] + 1;
	float parts[4];
	if (trace > 1) {
		const float s = 2 * root(trace);
		parts[0] = (matrix->m[1][2] - matrix->m[2][1]) / s;
		parts[1] = (matrix->m[2][0] - matrix->m[0][2]) / s;
		parts[2] = (matrix->m[0][1] - matrix->m[1][0]) / s;
		parts[3] = s / 4;
	} else {
		/* From the longest part of the diagonal, so that the division is by a large number. */
		int a = 0;
		for (int axis = 1; axis < 3; ++axis)
			if (matrix->m[axis][axis] > matrix->m[a][a])
				a = axis;
		const int b = (a + 1) % 3, c = (a + 2) % 3;
		const float s = 2 * root(1 + matrix->m[a][a] - matrix->m[b][b] - matrix->m[c][c]);
		parts[a] = s / 4;
		parts[b] = (matrix->m[a][b] + matrix->m[b][a]) / s;
		parts[c] = (matrix->m[a][c] + matrix->m[c][a]) / s;
		parts[3] = (matrix->m[b][c] - matrix->m[c][b]) / s;
	}
	memcpy(out, parts, sizeof parts);
	return out;
}

D3DXQUATERNION *WINAPI D3DXQuaternionRotationYawPitchRoll(D3DXQUATERNION *out, FLOAT yaw, FLOAT pitch, FLOAT roll)
{
	const float sy = sine(yaw / 2), cy = cosine(yaw / 2), sp = sine(pitch / 2), cp = cosine(pitch / 2), sr = sine(roll / 2), cr = cosine(roll / 2);
	out->x = sy * cp * sr + cy * sp * cr;
	out->y = sy * cp * cr - cy * sp * sr;
	out->z = cy * cp * sr - sy * sp * cr;
	out->w = cy * cp * cr + sy * sp * sr;
	return out;
}

/* The shorter way round; two that are nearly the same are interpolated in a line. */
D3DXQUATERNION *WINAPI D3DXQuaternionSlerp(D3DXQUATERNION *out, const D3DXQUATERNION *a, const D3DXQUATERNION *b, FLOAT t)
{
	float cosine_between = dot(a, b), from = 1 - t, to = t, sign = 1;
	if (cosine_between < 0) {
		cosine_between = -cosine_between;
		sign = -1;
	}
	if (1 - cosine_between > 0.001f) {
		const double angle = acos(cosine_between), by = 1 / sin(angle);
		from = (float)(sin(angle * from) * by);
		to = (float)(sin(angle * to) * by);
	}
	const D3DXQUATERNION first = scaled(a, from), second = scaled(b, sign * to);
	*out = sum(&first, &second);
	return out;
}

D3DXQUATERNION *WINAPI D3DXQuaternionBaryCentric(D3DXQUATERNION *out, const D3DXQUATERNION *a, const D3DXQUATERNION *b, const D3DXQUATERNION *c,
	FLOAT f, FLOAT g)
{
	const float both = f + g;
	if (!both) {
		*out = *a;
		return out;
	}
	D3DXQUATERNION first, second;
	D3DXQuaternionSlerp(&first, a, b, both);
	D3DXQuaternionSlerp(&second, a, c, both);
	return D3DXQuaternionSlerp(out, &first, &second, g / both);
}

D3DXQUATERNION *WINAPI D3DXQuaternionSquad(D3DXQUATERNION *out, const D3DXQUATERNION *from, const D3DXQUATERNION *a, const D3DXQUATERNION *b,
	const D3DXQUATERNION *to, FLOAT t)
{
	D3DXQUATERNION ends, inner;
	D3DXQuaternionSlerp(&ends, from, to, t);
	D3DXQuaternionSlerp(&inner, a, b, t);
	return D3DXQuaternionSlerp(out, &ends, &inner, 2 * t * (1 - t));
}

/* The one of a quaternion and its opposite, which turn the same way, that is nearer to another. */
static D3DXQUATERNION nearer(const D3DXQUATERNION *q, const D3DXQUATERNION *to)
{
	return scaled(q, dot(q, to) < 0 ? -1 : 1);
}

/* The control point between a rotation's two neighbours. */
static D3DXQUATERNION control(const D3DXQUATERNION *at, const D3DXQUATERNION *before, const D3DXQUATERNION *after)
{
	D3DXQUATERNION back, one, two;
	D3DXQuaternionInverse(&back, at);
	D3DXQuaternionLn(&one, D3DXQuaternionMultiply(&one, &back, before));
	D3DXQuaternionLn(&two, D3DXQuaternionMultiply(&two, &back, after));
	one = sum(&one, &two);
	one = scaled(&one, -0.25f);
	D3DXQuaternionExp(&one, &one);
	D3DXQuaternionMultiply(&one, at, &one);
	return one;
}

void WINAPI D3DXQuaternionSquadSetup(D3DXQUATERNION *a, D3DXQUATERNION *b, D3DXQUATERNION *c, const D3DXQUATERNION *q0, const D3DXQUATERNION *q1,
	const D3DXQUATERNION *q2, const D3DXQUATERNION *q3)
{
	const D3DXQUATERNION at = *q1, before = nearer(q0, &at), next = nearer(q2, &at), last = nearer(q3, &next);
	*a = control(&at, &before, &next);
	*b = control(&next, &at, &last);
	*c = next;
}

/* The stack of matrices, whose top one the calls change. */

typedef struct {
	ID3DXMatrixStack ID3DXMatrixStack_iface;
	LONG references;
	UINT top, room;
	D3DXMATRIX *matrices;
} matrix_stack;

static matrix_stack *stack_of(ID3DXMatrixStack *iface)
{
	return CONTAINING_RECORD(iface, matrix_stack, ID3DXMatrixStack_iface);
}

static HRESULT WINAPI stack_query(ID3DXMatrixStack *iface, REFIID riid, void **out)
{
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ID3DXMatrixStack) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	iface->lpVtbl->AddRef(iface);
	return S_OK;
}

static ULONG WINAPI stack_add(ID3DXMatrixStack *iface)
{
	return InterlockedIncrement(&stack_of(iface)->references);
}

static ULONG WINAPI stack_release(ID3DXMatrixStack *iface)
{
	matrix_stack *const self = stack_of(iface);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		FREE(self->matrices);
		FREE(self);
	}
	return left;
}

static HRESULT WINAPI stack_pop(ID3DXMatrixStack *iface)
{
	matrix_stack *const self = stack_of(iface);
	if (self->top)
		--self->top;
	return D3D_OK;
}

static HRESULT WINAPI stack_push(ID3DXMatrixStack *iface)
{
	matrix_stack *const self = stack_of(iface);
	if (self->top + 1 == self->room) {
		D3DXMATRIX *const matrices = grow(self->matrices, self->room * 2 * sizeof *matrices);
		if (!matrices)
			return E_OUTOFMEMORY;
		self->matrices = matrices;
		self->room *= 2;
	}
	self->matrices[self->top + 1] = self->matrices[self->top];
	++self->top;
	return D3D_OK;
}

static D3DXMATRIX *WINAPI stack_get_top(ID3DXMatrixStack *iface)
{
	return stack_of(iface)->matrices + stack_of(iface)->top;
}

static HRESULT WINAPI stack_identity(ID3DXMatrixStack *iface)
{
	D3DXMatrixIdentity(stack_get_top(iface));
	return D3D_OK;
}

static HRESULT WINAPI stack_load(ID3DXMatrixStack *iface, const D3DXMATRIX *matrix)
{
	*stack_get_top(iface) = *matrix;
	return D3D_OK;
}

static HRESULT WINAPI stack_multiply(ID3DXMatrixStack *iface, const D3DXMATRIX *matrix)
{
	D3DXMATRIX *const top = stack_get_top(iface);
	D3DXMatrixMultiply(top, top, matrix);
	return D3D_OK;
}

static HRESULT WINAPI stack_multiply_local(ID3DXMatrixStack *iface, const D3DXMATRIX *matrix)
{
	D3DXMATRIX *const top = stack_get_top(iface);
	D3DXMatrixMultiply(top, matrix, top);
	return D3D_OK;
}

/* Each step after what the top matrix does, and the local form before it. */
#define STACK_STEP(name, parameters, make) \
	static HRESULT WINAPI stack_##name parameters { D3DXMATRIX step; return stack_multiply(iface, make); } \
	static HRESULT WINAPI stack_##name##_local parameters { D3DXMATRIX step; return stack_multiply_local(iface, make); }
STACK_STEP(axis, (ID3DXMatrixStack *iface, const D3DXVECTOR3 *axis, FLOAT angle), D3DXMatrixRotationAxis(&step, axis, angle))
STACK_STEP(turn, (ID3DXMatrixStack *iface, FLOAT yaw, FLOAT pitch, FLOAT roll), D3DXMatrixRotationYawPitchRoll(&step, yaw, pitch, roll))
STACK_STEP(scale, (ID3DXMatrixStack *iface, FLOAT x, FLOAT y, FLOAT z), D3DXMatrixScaling(&step, x, y, z))
STACK_STEP(move, (ID3DXMatrixStack *iface, FLOAT x, FLOAT y, FLOAT z), D3DXMatrixTranslation(&step, x, y, z))

static ID3DXMatrixStackVtbl stack_methods = {stack_query, stack_add, stack_release, stack_pop, stack_push, stack_identity, stack_load,
	stack_multiply, stack_multiply_local, stack_axis, stack_axis_local, stack_turn, stack_turn_local, stack_scale, stack_scale_local, stack_move,
	stack_move_local, stack_get_top};

HRESULT WINAPI D3DXCreateMatrixStack(DWORD flags, ID3DXMatrixStack **out)
{
	(void)flags;
	matrix_stack *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->room = 32;
	self->matrices = ALLOC(self->room * sizeof *self->matrices);
	if (!self->matrices) {
		FREE(self);
		return E_OUTOFMEMORY;
	}
	self->ID3DXMatrixStack_iface.lpVtbl = &stack_methods;
	self->references = 1;
	D3DXMatrixIdentity(self->matrices);
	*out = &self->ID3DXMatrixStack_iface;
	return D3D_OK;
}
