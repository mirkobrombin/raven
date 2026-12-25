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

D3DXCOLOR *WINAPI D3DXColorAdjustSaturation(D3DXCOLOR *out, const D3DXCOLOR *color, FLOAT saturation)
{
	const float gray = color->r * 0.2125f + color->g * 0.7154f + color->b * 0.0721f;
	out->r = gray + saturation * (color->r - gray);
	out->g = gray + saturation * (color->g - gray);
	out->b = gray + saturation * (color->b - gray);
	out->a = color->a;
	return out;
}

FLOAT WINAPI D3DXFresnelTerm(FLOAT cos_theta, FLOAT refraction)
{
	const float g = root(refraction * refraction + cos_theta * cos_theta - 1), sum = g + cos_theta, difference = g - cos_theta;
	const float a = cos_theta * sum - 1, b = cos_theta * difference + 1;
	return difference * difference / (2 * sum * sum) * (a * a / (b * b) + 1);
}

/* Half floats of this library have no infinities: the highest exponent is a number like the others, and what is too large becomes the
 * largest one. */
D3DXFLOAT16 *WINAPI D3DXFloat32To16Array(D3DXFLOAT16 *out, const FLOAT *in, UINT count)
{
	for (UINT index = 0; index < count; ++index) {
		UINT bits;
		memcpy(&bits, in + index, sizeof bits);
		const UINT sign = bits >> 16 & 0x8000;
		const int exponent = (int)(bits >> 23 & 0xff) - 127 + 15;
		UINT mantissa = bits & 0x7fffff, made;
		if (exponent > 31)
			made = 0x7fff;
		else if (exponent < -10)
			made = 0;
		else {
			UINT shift = 13;
			if (exponent <= 0) {
				mantissa |= 0x800000;
				shift += 1 - exponent;
			}
			made = (exponent > 0 ? (UINT)exponent << 10 : 0) + (mantissa >> shift);
			const UINT rest = mantissa & ((1u << shift) - 1), half = 1u << (shift - 1);
			if (rest > half || (rest == half && (made & 1)))
				++made;
			made = MIN(made, 0x7fff);
		}
		out[index].value = (WORD)(sign | made);
	}
	return out;
}

FLOAT *WINAPI D3DXFloat16To32Array(FLOAT *out, const D3DXFLOAT16 *in, UINT count)
{
	/* From the end: a program may widen an array in place. */
	for (UINT index = count; index--;) {
		const UINT value = in[index].value, exponent = value >> 10 & 31, mantissa = value & 0x3ff;
		float made;
		if (exponent) {
			const UINT bits = (exponent - 15 + 127) << 23 | mantissa << 13;
			memcpy(&made, &bits, sizeof made);
		} else
			made = mantissa / 16777216.0f;
		out[index] = value & 0x8000 ? -made : made;
	}
	return out;
}

/* Planes. */

D3DXPLANE *WINAPI D3DXPlaneFromPointNormal(D3DXPLANE *out, const D3DXVECTOR3 *point, const D3DXVECTOR3 *normal)
{
	const D3DXPLANE made = {normal->x, normal->y, normal->z, -dot3(point, normal)};
	*out = made;
	return out;
}

D3DXPLANE *WINAPI D3DXPlaneFromPoints(D3DXPLANE *out, const D3DXVECTOR3 *a, const D3DXVECTOR3 *b, const D3DXVECTOR3 *c)
{
	const D3DXVECTOR3 first = minus3(b, a), second = minus3(c, a), across = cross3(&first, &second);
	D3DXVECTOR3 normal;
	D3DXVec3Normalize(&normal, &across);
	return D3DXPlaneFromPointNormal(out, a, &normal);
}

D3DXVECTOR3 *WINAPI D3DXPlaneIntersectLine(D3DXVECTOR3 *out, const D3DXPLANE *plane, const D3DXVECTOR3 *a, const D3DXVECTOR3 *b)
{
	const D3DXVECTOR3 normal = {plane->a, plane->b, plane->c}, along = minus3(b, a);
	const float slope = dot3(&normal, &along);
	if (!slope)
		return NULL;
	const float place = (plane->d + dot3(&normal, a)) / slope;
	const D3DXVECTOR3 made = {a->x - place * along.x, a->y - place * along.y, a->z - place * along.z};
	*out = made;
	return out;
}

D3DXPLANE *WINAPI D3DXPlaneNormalize(D3DXPLANE *out, const D3DXPLANE *plane)
{
	const float length = root(plane->a * plane->a + plane->b * plane->b + plane->c * plane->c);
	const D3DXPLANE made = {length ? plane->a / length : 0, length ? plane->b / length : 0, length ? plane->c / length : 0,
		length ? plane->d / length : 0};
	*out = made;
	return out;
}

D3DXPLANE *WINAPI D3DXPlaneTransform(D3DXPLANE *out, const D3DXPLANE *plane, const D3DXMATRIX *matrix)
{
	const D3DXVECTOR4 made = row_times(plane->a, plane->b, plane->c, plane->d, matrix);
	memcpy(out, &made, sizeof *out);
	return out;
}
ARRAY_OF(D3DXPlaneTransform, D3DXPLANE, D3DXPLANE)

/* Matrices. */

static void fill(D3DXMATRIX *out, float a, float b, float c, float d)
{
	memset(out, 0, sizeof *out);
	out->m[0][0] = a;
	out->m[1][1] = b;
	out->m[2][2] = c;
	out->m[3][3] = d;
}

D3DXMATRIX *WINAPI D3DXMatrixMultiply(D3DXMATRIX *out, const D3DXMATRIX *a, const D3DXMATRIX *b)
{
	D3DXMATRIX made;
	for (int row = 0; row < 4; ++row)
		for (int column = 0; column < 4; ++column)
			made.m[row][column] = a->m[row][0] * b->m[0][column] + a->m[row][1] * b->m[1][column] + a->m[row][2] * b->m[2][column] +
				a->m[row][3] * b->m[3][column];
	*out = made;
	return out;
}

D3DXMATRIX *WINAPI D3DXMatrixTranspose(D3DXMATRIX *out, const D3DXMATRIX *matrix)
{
	const D3DXMATRIX from = *matrix;
	for (int row = 0; row < 4; ++row)
		for (int column = 0; column < 4; ++column)
			out->m[row][column] = from.m[column][row];
	return out;
}

D3DXMATRIX *WINAPI D3DXMatrixMultiplyTranspose(D3DXMATRIX *out, const D3DXMATRIX *a, const D3DXMATRIX *b)
{
	D3DXMatrixMultiply(out, a, b);
	return D3DXMatrixTranspose(out, out);
}

/* The two by two determinants of the matrix's upper and lower halves, which its determinant and inverse are made of. */
static void halves(const D3DXMATRIX *matrix, float upper[6], float lower[6])
{
	static const BYTE pairs[6][2] = {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}};
	for (int pair = 0; pair < 6; ++pair) {
		const int a = pairs[pair][0], b = pairs[pair][1];
		upper[pair] = matrix->m[0][a] * matrix->m[1][b] - matrix->m[0][b] * matrix->m[1][a];
		lower[pair] = matrix->m[2][a] * matrix->m[3][b] - matrix->m[2][b] * matrix->m[3][a];
	}
}

static float whole_determinant(const float s[6], const float c[6])
{
	return s[0] * c[5] - s[1] * c[4] + s[2] * c[3] + s[3] * c[2] - s[4] * c[1] + s[5] * c[0];
}

FLOAT WINAPI D3DXMatrixDeterminant(const D3DXMATRIX *matrix)
{
	float upper[6], lower[6];
	halves(matrix, upper, lower);
	return whole_determinant(upper, lower);
}
