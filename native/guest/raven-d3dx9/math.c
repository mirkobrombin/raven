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
