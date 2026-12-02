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
static float curve_at(const X3DAUDIO_DISTANCE_CURVE *curve, float distance)
{
	const X3DAUDIO_DISTANCE_CURVE_POINT *points = curve->pPoints;
	for (UINT32 index = 1; index < curve->PointCount; ++index)
		if (distance <= points[index].Distance) {
			const float span = points[index].Distance - points[index - 1].Distance;
			const float part = span > 0 ? (distance - points[index - 1].Distance) / span : 1;
			return points[index - 1].DSPSetting + (points[index].DSPSetting - points[index - 1].DSPSetting) * part;
		}
	return points[curve->PointCount - 1].DSPSetting;
}

/* A cone's value between its inner and outer one, by the angle off its axis. */
static float cone_at(const X3DAUDIO_CONE *cone, float angle, float inner, float outer)
{
	if (angle <= cone->InnerAngle / 2)
		return inner;
	if (angle >= cone->OuterAngle / 2)
		return outer;
	return inner + (outer - inner) * (angle - cone->InnerAngle / 2) / ((cone->OuterAngle - cone->InnerAngle) / 2);
}

static vector unit(vector a)
{
	const float size = length(a);
	return size > 0 ? scaled(a, 1 / size) : a;
}

/* Gains onto the speakers for one azimuth, at constant power between its two neighbours. Where those two lie more than half a turn
 * apart, as on stereo, a sound in that gap is mirrored front to back, and one still in it goes to the nearer speaker. */
static void pan(const instance *self, UINT32 flags, float azimuth, float *gains)
{
	float azimuths[32];
	UINT32 count = 0, channels[32];
	for (UINT32 bit = 0, channel = 0; bit < 32; ++bit) {
		if (!(self->mask & 1u << bit))
			continue;
		gains[channel] = 0;
		if (bit < ARRAYSIZE(speaker_azimuths) && speaker_azimuths[bit] >= 0 && !(flags & X3DAUDIO_CALCULATE_ZEROCENTER && bit == 2))
			azimuths[count] = speaker_azimuths[bit], channels[count++] = channel;
		++channel;
	}
	if (count < 2) {
		if (count)
			gains[channels[0]] = 1;
		return;
	}
	for (int pass = 0; pass < 2; ++pass) {
		UINT32 before = 0, after = 0;
		float behind = TAU, ahead = TAU;
		for (UINT32 index = 0; index < count; ++index) {
			const float back = fmodf(azimuth - azimuths[index] + TAU, TAU), forth = fmodf(azimuths[index] - azimuth + TAU, TAU);
			/* On a speaker, within rounding: that speaker alone. */
			if (back < 1e-4f || forth < 1e-4f) {
				gains[channels[index]] = 1;
				return;
			}
			if (back < behind)
				behind = back, before = index;
			if (forth < ahead)
				ahead = forth, after = index;
		}
		const float span = behind + ahead;
		if (span <= TAU / 2) {
			const float part = behind / span;
			gains[channels[before]] = (float)cos(part * TAU / 4);
			gains[channels[after]] += (float)sin(part * TAU / 4);
			return;
		}
		if (pass) {
			gains[channels[behind < ahead ? before : after]] = 1;
			return;
		}
		azimuth = fmodf(TAU * 1.5f - azimuth, TAU);
	}
}

/* The distance law where an emitter gives no curve: full volume up to the scaler, then the scaler over the distance. */
static float distance_gain(const X3DAUDIO_DISTANCE_CURVE *curve, float distance, float scaler)
{
	if (curve && curve->pPoints && curve->PointCount)
		return curve_at(curve, distance / scaler);
	return distance <= scaler ? 1 : scaler / distance;
}

void __cdecl X3DAudioCalculate(const X3DAUDIO_HANDLE handle, const X3DAUDIO_LISTENER *listener, const X3DAUDIO_EMITTER *emitter,
	UINT32 flags, X3DAUDIO_DSP_SETTINGS *settings)
{
	const instance *self = (const instance *)handle;
	const vector front = unit(listener->OrientFront), right = unit(cross(listener->OrientTop, listener->OrientFront));
	const vector apart = minus(listener->Position, emitter->Position), towards = unit(apart);
	const float distance = length(apart), scaler = emitter->CurveDistanceScaler > 0 ? emitter->CurveDistanceScaler : 1;
	/* The cones: the emitter's by the angle from its front to the listener, the listener's by the angle from its front to the
	 * emitter. */
	const float emitter_angle = distance > 0 ? (float)acos(fmaxf(-1, fminf(1, dot(unit(emitter->OrientFront), towards)))) : 0;
	const float listener_angle = distance > 0 ? (float)acos(fmaxf(-1, fminf(1, -dot(front, towards)))) : 0;
	float volume = 1, lpf = 1, reverb = 1;
	if (emitter->pCone) {
		volume *= cone_at(emitter->pCone, emitter_angle, emitter->pCone->InnerVolume, emitter->pCone->OuterVolume);
		lpf *= cone_at(emitter->pCone, emitter_angle, emitter->pCone->InnerLPF, emitter->pCone->OuterLPF);
		reverb *= cone_at(emitter->pCone, emitter_angle, emitter->pCone->InnerReverb, emitter->pCone->OuterReverb);
	}
	if (listener->pCone) {
		volume *= cone_at(listener->pCone, listener_angle, listener->pCone->InnerVolume, listener->pCone->OuterVolume);
		lpf *= cone_at(listener->pCone, listener_angle, listener->pCone->InnerLPF, listener->pCone->OuterLPF);
		reverb *= cone_at(listener->pCone, listener_angle, listener->pCone->InnerReverb, listener->pCone->OuterReverb);
	}
	const UINT32 sources = settings->SrcChannelCount, targets = settings->DstChannelCount < self->speakers ? settings->DstChannelCount :
		self->speakers;
	const int lfe = self->mask & SPEAKER_LOW_FREQUENCY ? __builtin_popcount(self->mask & (SPEAKER_LOW_FREQUENCY - 1)) : -1;
	if (flags & X3DAUDIO_CALCULATE_MATRIX && settings->pMatrixCoefficients) {
		float *matrix = settings->pMatrixCoefficients, gains[32];
		const float gain = volume * distance_gain(emitter->pVolumeCurve, distance, scaler);
		const float bass = distance_gain(emitter->pLFECurve, distance, scaler);
		const vector emitter_right = unit(cross(emitter->OrientTop, emitter->OrientFront)), emitter_front = unit(emitter->OrientFront);
		memset(matrix, 0, sources * settings->DstChannelCount * sizeof *matrix);
		for (UINT32 source = 0; source < sources; ++source) {
			const float azimuth = sources > 1 && emitter->pChannelAzimuths ? emitter->pChannelAzimuths[source] : 0;
			if (azimuth >= TAU) {
				if (lfe >= 0 && (UINT32)lfe < targets)
					matrix[lfe * sources + source] = bass;
				continue;
			}
			/* A channel of a multichannel emitter sits on a circle of ChannelRadius around it, at its azimuth from the emitter's front. */
			vector at = emitter->Position;
			if (sources > 1)
				at = plus(at, scaled(plus(scaled(emitter_right, (float)sin(azimuth)), scaled(emitter_front, (float)cos(azimuth))),
					emitter->ChannelRadius));
			const vector seen = minus(at, listener->Position);
			const float x = dot(seen, right), z = dot(seen, front);
			pan(self, flags, x || z ? fmodf((float)atan2(x, z) + TAU, TAU) : 0, gains);
			/* Inside the inner radius the sound spreads to every speaker as the listener nears its centre. */
			const float spread = emitter->InnerRadius > 0 && distance < emitter->InnerRadius ? 1 - distance / emitter->InnerRadius : 0;
			for (UINT32 target = 0; target < targets; ++target)
				if ((int)target != lfe)
					matrix[target * sources + source] = gain * ((1 - spread) * gains[target] + spread / (float)sqrt(targets - (lfe >= 0)));
			if (flags & X3DAUDIO_CALCULATE_REDIRECT_TO_LFE && lfe >= 0 && (UINT32)lfe < targets)
				matrix[lfe * sources + source] += bass;
		}
	}
	/* Two speakers hear a sound off to one side later on the far one, by up to the milliseconds sound takes across a head. Only a
	 * stereo target has delays: the array of any other may be shorter than its channels. */
	if (flags & X3DAUDIO_CALCULATE_DELAY && settings->pDelayTimes) {
		const float side = distance > 0 ? dot(scaled(towards, -1), right) : 0;
		if (settings->DstChannelCount == 2) {
			settings->pDelayTimes[0] = side > 0 ? side * 0.68f : 0;
			settings->pDelayTimes[1] = side < 0 ? -side * 0.68f : 0;
		}
	}
	if (flags & X3DAUDIO_CALCULATE_LPF_DIRECT)
		settings->LPFDirectCoefficient = lpf * (emitter->pLPFDirectCurve ? distance_gain(emitter->pLPFDirectCurve, distance, scaler) : 1);
	if (flags & X3DAUDIO_CALCULATE_LPF_REVERB)
		settings->LPFReverbCoefficient = lpf * (emitter->pLPFReverbCurve ? distance_gain(emitter->pLPFReverbCurve, distance, scaler) : 1);
	if (flags & X3DAUDIO_CALCULATE_REVERB)
		settings->ReverbLevel = reverb * distance_gain(emitter->pReverbCurve, distance, scaler);
	/* The emitter's and the listener's speed along the line from one to the other, each kept below the speed of sound. */
	settings->EmitterVelocityComponent = distance > 0 ? dot(emitter->Velocity, towards) * emitter->DopplerScaler : 0;
	settings->ListenerVelocityComponent = distance > 0 ? dot(listener->Velocity, towards) * emitter->DopplerScaler : 0;
	if (flags & X3DAUDIO_CALCULATE_DOPPLER) {
		const float limit = self->speed * 0.99f;
		const float from = fminf(settings->EmitterVelocityComponent, limit), to = fminf(settings->ListenerVelocityComponent, limit);
		settings->DopplerFactor = (self->speed - to) / (self->speed - from);
	}
	if (flags & X3DAUDIO_CALCULATE_EMITTER_ANGLE)
		settings->EmitterToListenerAngle = emitter_angle;
	settings->EmitterToListenerDistance = distance;
}
