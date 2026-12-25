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
