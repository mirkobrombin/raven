/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Vectors, planes, colors and matrices. Vectors are rows and multiply from the left, so a product applies its first matrix first. Every
 * function may write over what it reads. */
#include "d3dx.h"

#ifdef __i386__
/* The toolchain's square root for 32-bit programs reports a wrong argument through this. Nobody here listens. */
void __mingw_raise_matherr(int kind, const char *name, double first, double second, double result) {}
#endif

static float dot3(const D3DXVECTOR3 *a, const D3DXVECTOR3 *b)
{
	return a->x * b->x + a->y * b->y + a->z * b->z;
}

static D3DXVECTOR3 cross3(const D3DXVECTOR3 *a, const D3DXVECTOR3 *b)
{
	const D3DXVECTOR3 out = {a->y * b->z - a->z * b->y, a->z * b->x - a->x * b->z, a->x * b->y - a->y * b->x};
	return out;
}

static D3DXVECTOR3 minus3(const D3DXVECTOR3 *a, const D3DXVECTOR3 *b)
{
	const D3DXVECTOR3 out = {a->x - b->x, a->y - b->y, a->z - b->z};
	return out;
}

/* (x, y, z, w) times the matrix. */
static D3DXVECTOR4 row_times(float x, float y, float z, float w, const D3DXMATRIX *m)
{
	const D3DXVECTOR4 out = {x * m->m[0][0] + y * m->m[1][0] + z * m->m[2][0] + w * m->m[3][0],
		x * m->m[0][1] + y * m->m[1][1] + z * m->m[2][1] + w * m->m[3][1], x * m->m[0][2] + y * m->m[1][2] + z * m->m[2][2] + w * m->m[3][2],
		x * m->m[0][3] + y * m->m[1][3] + z * m->m[2][3] + w * m->m[3][3]};
	return out;
}

/* Vectors. */

static void weigh(float *out, int count, const float *const values[4], const float weights[4])
{
	float sums[4] = {0};
	for (int part = 0; part < count; ++part)
		for (int from = 0; from < 4; ++from)
			sums[part] += values[from][part] * weights[from];
	memcpy(out, sums, count * sizeof *out);
}

static void barycentric(float *out, int count, const void *a, const void *b, const void *c, float f, float g)
{
	const float *const values[4] = {a, b, c, a};
	const float weights[4] = {1 - f - g, f, g, 0};
	weigh(out, count, values, weights);
}

static void catmull_rom(float *out, int count, const void *a, const void *b, const void *c, const void *d, float s)
{
	const float *const values[4] = {a, b, c, d};
	const float s2 = s * s, s3 = s2 * s;
	const float weights[4] = {(-s3 + 2 * s2 - s) / 2, (3 * s3 - 5 * s2 + 2) / 2, (-3 * s3 + 4 * s2 + s) / 2, (s3 - s2) / 2};
	weigh(out, count, values, weights);
}

static void hermite(float *out, int count, const void *v1, const void *t1, const void *v2, const void *t2, float s)
{
	const float *const values[4] = {v1, t1, v2, t2};
	const float s2 = s * s, s3 = s2 * s;
	const float weights[4] = {2 * s3 - 3 * s2 + 1, s3 - 2 * s2 + s, -2 * s3 + 3 * s2, s3 - s2};
	weigh(out, count, values, weights);
}

static void normalize(float *out, const float *value, int count)
{
	float square = 0;
	for (int part = 0; part < count; ++part)
		square += value[part] * value[part];
	const float length = root(square);
	for (int part = 0; part < count; ++part)
		out[part] = length ? value[part] / length : 0;
}

#define VECTOR_FUNCTIONS(size) \
	D3DXVECTOR##size *WINAPI D3DXVec##size##BaryCentric(D3DXVECTOR##size *out, const D3DXVECTOR##size *a, const D3DXVECTOR##size *b, \
		const D3DXVECTOR##size *c, FLOAT f, FLOAT g) \
	{ \
		barycentric((float *)out, size, a, b, c, f, g); \
		return out; \
	} \
	D3DXVECTOR##size *WINAPI D3DXVec##size##CatmullRom(D3DXVECTOR##size *out, const D3DXVECTOR##size *a, const D3DXVECTOR##size *b, \
		const D3DXVECTOR##size *c, const D3DXVECTOR##size *d, FLOAT s) \
	{ \
		catmull_rom((float *)out, size, a, b, c, d, s); \
		return out; \
	} \
	D3DXVECTOR##size *WINAPI D3DXVec##size##Hermite(D3DXVECTOR##size *out, const D3DXVECTOR##size *v1, const D3DXVECTOR##size *t1, \
		const D3DXVECTOR##size *v2, const D3DXVECTOR##size *t2, FLOAT s) \
	{ \
		hermite((float *)out, size, v1, t1, v2, t2, s); \
		return out; \
	} \
	D3DXVECTOR##size *WINAPI D3DXVec##size##Normalize(D3DXVECTOR##size *out, const D3DXVECTOR##size *value) \
	{ \
		normalize((float *)out, (const float *)value, size); \
		return out; \
	}
VECTOR_FUNCTIONS(2)
VECTOR_FUNCTIONS(3)
VECTOR_FUNCTIONS(4)

/* One function for a vector and one for an array of them, where both strides are the program's. */
#define ARRAY_OF(name, to, from) \
	to *WINAPI name##Array(to *out, UINT out_stride, const from *in, UINT in_stride, const D3DXMATRIX *matrix, UINT count) \
	{ \
		for (UINT index = 0; index < count; ++index) \
			name((to *)((char *)out + (size_t)index * out_stride), (const from *)((const char *)in + (size_t)index * in_stride), matrix); \
		return out; \
	}

D3DXVECTOR4 *WINAPI D3DXVec2Transform(D3DXVECTOR4 *out, const D3DXVECTOR2 *in, const D3DXMATRIX *matrix)
{
	*out = row_times(in->x, in->y, 0, 1, matrix);
	return out;
}
ARRAY_OF(D3DXVec2Transform, D3DXVECTOR4, D3DXVECTOR2)

D3DXVECTOR2 *WINAPI D3DXVec2TransformCoord(D3DXVECTOR2 *out, const D3DXVECTOR2 *in, const D3DXMATRIX *matrix)
{
	const D3DXVECTOR4 moved = row_times(in->x, in->y, 0, 1, matrix);
	out->x = moved.x / moved.w;
	out->y = moved.y / moved.w;
	return out;
}
ARRAY_OF(D3DXVec2TransformCoord, D3DXVECTOR2, D3DXVECTOR2)

D3DXVECTOR2 *WINAPI D3DXVec2TransformNormal(D3DXVECTOR2 *out, const D3DXVECTOR2 *in, const D3DXMATRIX *matrix)
{
	const D3DXVECTOR4 moved = row_times(in->x, in->y, 0, 0, matrix);
	out->x = moved.x;
	out->y = moved.y;
	return out;
}
ARRAY_OF(D3DXVec2TransformNormal, D3DXVECTOR2, D3DXVECTOR2)

D3DXVECTOR4 *WINAPI D3DXVec3Transform(D3DXVECTOR4 *out, const D3DXVECTOR3 *in, const D3DXMATRIX *matrix)
{
	*out = row_times(in->x, in->y, in->z, 1, matrix);
	return out;
}
ARRAY_OF(D3DXVec3Transform, D3DXVECTOR4, D3DXVECTOR3)

D3DXVECTOR3 *WINAPI D3DXVec3TransformCoord(D3DXVECTOR3 *out, const D3DXVECTOR3 *in, const D3DXMATRIX *matrix)
{
	const D3DXVECTOR4 moved = row_times(in->x, in->y, in->z, 1, matrix);
	out->x = moved.x / moved.w;
	out->y = moved.y / moved.w;
	out->z = moved.z / moved.w;
	return out;
}
ARRAY_OF(D3DXVec3TransformCoord, D3DXVECTOR3, D3DXVECTOR3)

D3DXVECTOR3 *WINAPI D3DXVec3TransformNormal(D3DXVECTOR3 *out, const D3DXVECTOR3 *in, const D3DXMATRIX *matrix)
{
	const D3DXVECTOR4 moved = row_times(in->x, in->y, in->z, 0, matrix);
	out->x = moved.x;
	out->y = moved.y;
	out->z = moved.z;
	return out;
}
ARRAY_OF(D3DXVec3TransformNormal, D3DXVECTOR3, D3DXVECTOR3)

D3DXVECTOR4 *WINAPI D3DXVec4Transform(D3DXVECTOR4 *out, const D3DXVECTOR4 *in, const D3DXMATRIX *matrix)
{
	*out = row_times(in->x, in->y, in->z, in->w, matrix);
	return out;
}
ARRAY_OF(D3DXVec4Transform, D3DXVECTOR4, D3DXVECTOR4)

/* The vector at right angles to three others in four dimensions. */
D3DXVECTOR4 *WINAPI D3DXVec4Cross(D3DXVECTOR4 *out, const D3DXVECTOR4 *a, const D3DXVECTOR4 *b, const D3DXVECTOR4 *c)
{
	const float xy = b->x * c->y - b->y * c->x, xz = b->x * c->z - b->z * c->x, xw = b->x * c->w - b->w * c->x;
	const float yz = b->y * c->z - b->z * c->y, yw = b->y * c->w - b->w * c->y, zw = b->z * c->w - b->w * c->z;
	const D3DXVECTOR4 made = {a->y * zw - a->z * yw + a->w * yz, -(a->x * zw - a->z * xw + a->w * xz), a->x * yw - a->y * xw + a->w * xy,
		-(a->x * yz - a->y * xz + a->z * xy)};
	*out = made;
	return out;
}

/* The three matrices a point goes through; each may be left out. */
static void whole_transform(D3DXMATRIX *out, const D3DXMATRIX *projection, const D3DXMATRIX *view, const D3DXMATRIX *world)
{
	D3DXMatrixIdentity(out);
	if (world)
		D3DXMatrixMultiply(out, out, world);
	if (view)
		D3DXMatrixMultiply(out, out, view);
	if (projection)
		D3DXMatrixMultiply(out, out, projection);
}

static void to_viewport(D3DXVECTOR3 *point, const D3DVIEWPORT9 *viewport)
{
	point->x = viewport->X + (1 + point->x) * viewport->Width / 2;
	point->y = viewport->Y + (1 - point->y) * viewport->Height / 2;
	point->z = viewport->MinZ + point->z * (viewport->MaxZ - viewport->MinZ);
}

static void from_viewport(D3DXVECTOR3 *point, const D3DVIEWPORT9 *viewport)
{
	point->x = 2 * (point->x - viewport->X) / viewport->Width - 1;
	point->y = 1 - 2 * (point->y - viewport->Y) / viewport->Height;
	point->z = (point->z - viewport->MinZ) / (viewport->MaxZ - viewport->MinZ);
}

D3DXVECTOR3 *WINAPI D3DXVec3ProjectArray(D3DXVECTOR3 *out, UINT out_stride, const D3DXVECTOR3 *in, UINT in_stride, const D3DVIEWPORT9 *viewport,
	const D3DXMATRIX *projection, const D3DXMATRIX *view, const D3DXMATRIX *world, UINT count)
{
	D3DXMATRIX whole;
	whole_transform(&whole, projection, view, world);
	for (UINT index = 0; index < count; ++index) {
		D3DXVECTOR3 point;
		D3DXVec3TransformCoord(&point, (const D3DXVECTOR3 *)((const char *)in + (size_t)index * in_stride), &whole);
		if (viewport)
			to_viewport(&point, viewport);
		*(D3DXVECTOR3 *)((char *)out + (size_t)index * out_stride) = point;
	}
	return out;
}

D3DXVECTOR3 *WINAPI D3DXVec3Project(D3DXVECTOR3 *out, const D3DXVECTOR3 *in, const D3DVIEWPORT9 *viewport, const D3DXMATRIX *projection,
	const D3DXMATRIX *view, const D3DXMATRIX *world)
{
	return D3DXVec3ProjectArray(out, sizeof *out, in, sizeof *in, viewport, projection, view, world, 1);
}

D3DXVECTOR3 *WINAPI D3DXVec3UnprojectArray(D3DXVECTOR3 *out, UINT out_stride, const D3DXVECTOR3 *in, UINT in_stride, const D3DVIEWPORT9 *viewport,
	const D3DXMATRIX *projection, const D3DXMATRIX *view, const D3DXMATRIX *world, UINT count)
{
	D3DXMATRIX whole;
	whole_transform(&whole, projection, view, world);
	D3DXMatrixInverse(&whole, NULL, &whole);
	for (UINT index = 0; index < count; ++index) {
		D3DXVECTOR3 point = *(const D3DXVECTOR3 *)((const char *)in + (size_t)index * in_stride);
		if (viewport)
			from_viewport(&point, viewport);
		D3DXVec3TransformCoord((D3DXVECTOR3 *)((char *)out + (size_t)index * out_stride), &point, &whole);
	}
	return out;
}

D3DXVECTOR3 *WINAPI D3DXVec3Unproject(D3DXVECTOR3 *out, const D3DXVECTOR3 *in, const D3DVIEWPORT9 *viewport, const D3DXMATRIX *projection,
	const D3DXMATRIX *view, const D3DXMATRIX *world)
{
	return D3DXVec3UnprojectArray(out, sizeof *out, in, sizeof *in, viewport, projection, view, world, 1);
}

/* Colors and light. */

D3DXCOLOR *WINAPI D3DXColorAdjustContrast(D3DXCOLOR *out, const D3DXCOLOR *color, FLOAT contrast)
{
	out->r = 0.5f + contrast * (color->r - 0.5f);
	out->g = 0.5f + contrast * (color->g - 0.5f);
	out->b = 0.5f + contrast * (color->b - 0.5f);
	out->a = color->a;
	return out;
}
