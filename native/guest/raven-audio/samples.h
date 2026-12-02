/* SPDX-License-Identifier: MIT
 *
 * Samples of the integer and float formats of WAVEFORMATEX, which the guest's audio components read: a sample of 1 to 4 bytes as a float
 * in [-1, 1). An integer in a wider container is left-justified, as WAVEFORMATEXTENSIBLE lays it out, so its container alone decides.
 */
#ifndef RAVEN_AUDIO_SAMPLES_H
#define RAVEN_AUDIO_SAMPLES_H

#include <windows.h>
#include <string.h>

static inline float sample_of(const BYTE *at, UINT bytes, BOOL is_float)
{
	switch (bytes) {
	case 1:
		return (at[0] - 128) / 128.0f;
	case 2:
		return (short)(at[0] | at[1] << 8) / 32768.0f;
	case 3:
		return (int)((UINT)at[0] << 8 | (UINT)at[1] << 16 | (UINT)at[2] << 24) / 2147483648.0f;
	default:
		if (is_float) {
			float value;
			memcpy(&value, at, sizeof(value));
			return value;
		}
		return (int)((UINT)at[0] | (UINT)at[1] << 8 | (UINT)at[2] << 16 | (UINT)at[3] << 24) / 2147483648.0f;
	}
}

#endif
