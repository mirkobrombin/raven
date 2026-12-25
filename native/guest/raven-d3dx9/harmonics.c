/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Spherical harmonics up to order six, the library's basis for light from every side: value l * (l + 1) + m of a set belongs to band l and
 * to the cosine (m > 0) or sine (m < 0) of m times the angle about z, with the alternating sign of the associated Legendre functions. */
#include "d3dx.h"

#define PI 3.14159265358979323846

/* What a surface that scatters light evenly keeps of each band, over pi. */
static const double scattered[SH_HIGHEST] = {1, 2.0 / 3, 1.0 / 4, 0, -1.0 / 24, 0};

static int usable(UINT order)
{
	return order >= SH_LOWEST && order <= SH_HIGHEST;
}

static void evaluate(double *out, UINT order, double x, double y, double z)
{
	/* (x + iy)^m, and the Legendre functions without the power of the distance from the axis that it holds. */
	double real = 1, imaginary = 0, diagonal = 1;
	for (int m = 0; m < (int)order; ++m) {
		double before = 0, now = diagonal;
		for (int l = m; l < (int)order; ++l) {
			double ratio = 1;
			for (int factor = l - m + 1; factor <= l + m; ++factor)
				ratio *= factor;
			const double by = sqrt((2 * l + 1) / (4 * PI) / ratio) * now;
			if (m) {
				out[l * (l + 1) + m] = by * sqrt(2) * real;
				out[l * (l + 1) - m] = by * sqrt(2) * imaginary;
			} else
				out[l * (l + 1)] = by;
			const double next = ((2 * l + 1) * z * now - (l + m) * before) / (l - m + 1);
			before = now;
			now = next;
		}
		const double turned = real * x - imaginary * y;
		imaginary = real * y + imaginary * x;
		real = turned;
		diagonal *= -(2 * m + 1);
	}
}

FLOAT *WINAPI D3DXSHEvalDirection(FLOAT *out, UINT order, const D3DXVECTOR3 *direction)
{
	double values[SH_VALUES];
	if (!usable(order))
		return out;
	evaluate(values, order, direction->x, direction->y, direction->z);
	for (UINT index = 0; index < order * order; ++index)
		out[index] = (float)values[index];
	return out;
}

FLOAT *WINAPI D3DXSHAdd(FLOAT *out, UINT order, const FLOAT *a, const FLOAT *b)
{
	for (UINT index = 0; index < order * order; ++index)
		out[index] = a[index] + b[index];
	return out;
}

FLOAT *WINAPI D3DXSHScale(FLOAT *out, UINT order, const FLOAT *a, const FLOAT by)
{
	for (UINT index = 0; index < order * order; ++index)
		out[index] = a[index] * by;
	return out;
}

FLOAT WINAPI D3DXSHDot(UINT order, const FLOAT *a, const FLOAT *b)
{
	float sum = 0;
	for (UINT index = 0; index < order * order; ++index)
		sum += a[index] * b[index];
	return sum;
}

/* Directions and weights that integrate every polynomial up to degree eleven over the sphere exactly, enough for the product of three
 * functions of order four and of two of order six: six heights of Gauss and Legendre, twelve angles at each. */
enum { HEIGHTS = 6, ANGLES = 12, SAMPLES = HEIGHTS * ANGLES };

static void sample(int index, double direction[3], double *weight)
{
	static const double heights[3] = {0.2386191860831969, 0.6612093864662645, 0.9324695142031521};
	static const double weights[3] = {0.4679139345726910, 0.3607615730481386, 0.1713244923791704};
	const int height = index / ANGLES;
	const double z = height & 1 ? -heights[height / 2] : heights[height / 2], around = sqrt(1 - z * z), angle = 2 * PI * (index % ANGLES) / ANGLES;
	direction[0] = around * cos(angle);
	direction[1] = around * sin(angle);
	direction[2] = z;
	*weight = weights[height / 2] * 2 * PI / ANGLES;
}
