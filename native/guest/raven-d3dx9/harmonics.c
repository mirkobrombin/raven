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

static FLOAT *multiplied(FLOAT *out, UINT order, const FLOAT *a, const FLOAT *b)
{
	double sums[SH_VALUES] = {0};
	for (int index = 0; index < SAMPLES; ++index) {
		double direction[3], weight, basis[SH_VALUES], first = 0, second = 0;
		sample(index, direction, &weight);
		evaluate(basis, order, direction[0], direction[1], direction[2]);
		for (UINT value = 0; value < order * order; ++value) {
			first += basis[value] * a[value];
			second += basis[value] * b[value];
		}
		for (UINT value = 0; value < order * order; ++value)
			sums[value] += weight * first * second * basis[value];
	}
	for (UINT value = 0; value < order * order; ++value)
		out[value] = (float)sums[value];
	return out;
}

FLOAT *WINAPI D3DXSHMultiply2(FLOAT *out, const FLOAT *a, const FLOAT *b)
{
	return multiplied(out, 2, a, b);
}

FLOAT *WINAPI D3DXSHMultiply3(FLOAT *out, const FLOAT *a, const FLOAT *b)
{
	return multiplied(out, 3, a, b);
}

FLOAT *WINAPI D3DXSHMultiply4(FLOAT *out, const FLOAT *a, const FLOAT *b)
{
	return multiplied(out, 4, a, b);
}

FLOAT *WINAPI D3DXSHMultiply5(FLOAT *out, const FLOAT *a, const FLOAT *b)
{
	return multiplied(out, 5, a, b);
}

FLOAT *WINAPI D3DXSHMultiply6(FLOAT *out, const FLOAT *a, const FLOAT *b)
{
	return multiplied(out, 6, a, b);
}

/* What a turned function gives in a direction is what the function gives in that direction turned back. */
FLOAT *WINAPI D3DXSHRotate(FLOAT *out, UINT order, const D3DXMATRIX *matrix, const FLOAT *in)
{
	double sums[SH_VALUES] = {0};
	if (!usable(order))
		return out;
	for (int index = 0; index < SAMPLES; ++index) {
		double direction[3], back[3], weight, basis[SH_VALUES], value = 0;
		sample(index, direction, &weight);
		for (int axis = 0; axis < 3; ++axis)
			back[axis] = direction[0] * matrix->m[axis][0] + direction[1] * matrix->m[axis][1] + direction[2] * matrix->m[axis][2];
		evaluate(basis, order, back[0], back[1], back[2]);
		for (UINT part = 0; part < order * order; ++part)
			value += basis[part] * in[part];
		evaluate(basis, order, direction[0], direction[1], direction[2]);
		for (UINT part = 0; part < order * order; ++part)
			sums[part] += weight * value * basis[part];
	}
	for (UINT part = 0; part < order * order; ++part)
		out[part] = (float)sums[part];
	return out;
}

FLOAT *WINAPI D3DXSHRotateZ(FLOAT *out, UINT order, FLOAT angle, const FLOAT *in)
{
	if (!usable(order))
		return out;
	for (int l = 0; l < (int)order; ++l) {
		const int middle = l * (l + 1);
		out[middle] = in[middle];
		for (int m = 1; m <= l; ++m) {
			const float c = cosine(m * angle), s = sine(m * angle), along = in[middle + m], across = in[middle - m];
			out[middle + m] = c * along - s * across;
			out[middle - m] = s * along + c * across;
		}
	}
	return out;
}

/* Lights: each band of a source seen in one direction by a weight, and all of it scaled so that a white surface that faces the light and
 * scatters evenly sends back the intensity given. */
static HRESULT light(UINT order, const D3DXVECTOR3 *direction, const double bands[SH_HIGHEST], const float intensities[3], FLOAT *red, FLOAT *green,
	FLOAT *blue)
{
	FLOAT *const channels[3] = {red, green, blue};
	double basis[SH_VALUES], sent = 0;
	if (!usable(order))
		return D3DERR_INVALIDCALL;
	evaluate(basis, order, direction->x, direction->y, direction->z);
	for (UINT band = 0; band < order; ++band)
		sent += (2 * band + 1) / (4 * PI) * scattered[band] * bands[band];
	for (int channel = 0; channel < 3; ++channel)
		for (UINT band = 0; channels[channel] && band < order; ++band)
			for (UINT index = band * band; index < (band + 1) * (band + 1); ++index)
				channels[channel][index] = (float)(basis[index] * bands[band] * intensities[channel] / sent);
	return D3D_OK;
}

HRESULT WINAPI D3DXSHEvalDirectionalLight(UINT order, const D3DXVECTOR3 *direction, FLOAT red_intensity, FLOAT green_intensity, FLOAT blue_intensity,
	FLOAT *red, FLOAT *green, FLOAT *blue)
{
	static const double even[SH_HIGHEST] = {1, 1, 1, 1, 1, 1};
	const float intensities[3] = {red_intensity, green_intensity, blue_intensity};
	return light(order, direction, even, intensities, red, green, blue);
}

/* The integral of each Legendre polynomial over a cap of the sphere that reaches the angle from its middle. */
static void cap(double bands[SH_HIGHEST], double angle)
{
	const double edge = cos(angle);
	double before = 1, now = edge;
	bands[0] = 2 * PI * (1 - edge);
	for (int l = 1; l < SH_HIGHEST; ++l) {
		const double next = ((2 * l + 1) * edge * now - l * before) / (l + 1);
		bands[l] = 2 * PI * (before - next) / (2 * l + 1);
		before = now;
		now = next;
	}
}

HRESULT WINAPI D3DXSHEvalConeLight(UINT order, const D3DXVECTOR3 *direction, FLOAT radius, FLOAT red_intensity, FLOAT green_intensity,
	FLOAT blue_intensity, FLOAT *red, FLOAT *green, FLOAT *blue)
{
	const float intensities[3] = {red_intensity, green_intensity, blue_intensity};
	double bands[SH_HIGHEST];
	if (radius <= 0)
		return D3DXSHEvalDirectionalLight(order, direction, red_intensity, green_intensity, blue_intensity, red, green, blue);
	cap(bands, MIN(radius, PI));
	return light(order, direction, bands, intensities, red, green, blue);
}

HRESULT WINAPI D3DXSHEvalSphericalLight(UINT order, const D3DXVECTOR3 *place, FLOAT radius, FLOAT red_intensity, FLOAT green_intensity,
	FLOAT blue_intensity, FLOAT *red, FLOAT *green, FLOAT *blue)
{
	const float distance = root(place->x * place->x + place->y * place->y + place->z * place->z);
	D3DXVECTOR3 direction;
	D3DXVec3Normalize(&direction, place);
	return D3DXSHEvalConeLight(order, &direction, radius < distance ? (float)asin(radius / distance) : (float)(PI / 2), red_intensity,
		green_intensity, blue_intensity, red, green, blue);
}

/* The light of a sky that goes from one color at its top to another at its bottom. */
HRESULT WINAPI D3DXSHEvalHemisphereLight(UINT order, const D3DXVECTOR3 *direction, D3DXCOLOR top, D3DXCOLOR bottom, FLOAT *red, FLOAT *green,
	FLOAT *blue)
{
	FLOAT *const channels[3] = {red, green, blue};
	const float above[3] = {top.r, top.g, top.b}, below[3] = {bottom.r, bottom.g, bottom.b};
	double basis[SH_VALUES];
	if (!usable(order))
		return D3DERR_INVALIDCALL;
	evaluate(basis, 2, direction->x, direction->y, direction->z);
	for (int channel = 0; channel < 3; ++channel) {
		FLOAT *const out = channels[channel];
		if (!out)
			continue;
		memset(out, 0, order * order * sizeof *out);
		out[0] = (float)((above[channel] + below[channel]) / 2 * sqrt(4 * PI));
		for (int index = 1; index < 4; ++index)
			out[index] = (float)((above[channel] - below[channel]) / 2 * 4 * PI / 3 * basis[index]);
	}
	return D3D_OK;
}
