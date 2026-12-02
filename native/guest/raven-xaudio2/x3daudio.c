/* SPDX-License-Identifier: MIT
 *
 * X3DAudio, which xaudio2_9.dll exports: X3DAudioInitialize keeps a speaker layout and the speed of sound in the program's handle, and
 * X3DAudioCalculate places an emitter around a listener in the listener's left-handed frame (x right, y up, z ahead). Each emitter
 * channel is panned at constant power between the two speakers whose azimuths it lies between (the LFE takes no part, nor the centre
 * with X3DAUDIO_CALCULATE_ZEROCENTER), spread over all of them inside the inner radius, and scaled by the volume curve over distance,
 * the inverse distance beyond CurveDistanceScaler where there is none, and by the cones. Delay, low-pass, reverb, Doppler and the angle
 * follow from the same geometry.
 */
#include "xaudio2_private.h"
#include <x3daudio.h>
#include <math.h>

#define TAU 6.283185307179586f

/* What the handle holds, within its twenty bytes. */
typedef struct instance {
	UINT32 mask, speakers;
	float speed;
} instance;

typedef X3DAUDIO_VECTOR vector;

static vector minus(vector a, vector b) { return (vector){a.x - b.x, a.y - b.y, a.z - b.z}; }
static vector scaled(vector a, float by) { return (vector){a.x * by, a.y * by, a.z * by}; }
static vector plus(vector a, vector b) { return (vector){a.x + b.x, a.y + b.y, a.z + b.z}; }
static float dot(vector a, vector b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float length(vector a) { return (float)sqrt(dot(a, a)); }
static vector cross(vector a, vector b) { return (vector){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

/* The azimuth of each speaker a mask may name, in radians clockwise from ahead, in the order of the mask's bits. */
static const float speaker_azimuths[] = {7 * TAU / 8, TAU / 8, 0, -1, 5 * TAU / 8, 3 * TAU / 8, 15 * TAU / 16, TAU / 16, TAU / 2,
	3 * TAU / 4, TAU / 4};

HRESULT __cdecl X3DAudioInitialize(UINT32 mask, float speed, X3DAUDIO_HANDLE handle)
{
	instance *self = (instance *)handle;
	if (!mask || !(speed >= 1e-6f) || !handle)
		return E_INVALIDARG;
	self->mask = mask;
	self->speakers = __builtin_popcount(mask);
	self->speed = speed;
	return S_OK;
}

/* A curve over distance, normalised by the scaler, held at its last point beyond it. */
