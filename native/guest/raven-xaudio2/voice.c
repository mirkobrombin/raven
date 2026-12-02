/* SPDX-License-Identifier: MIT
 *
 * What every voice has: its details, the voices it sends to and their matrices, its volumes and its filter. A voice sends to the mastering
 * voice unless it is given its sends; where it has no matrix of its own, a mono voice sends to the front left and right speakers at full
 * scale and every other channel to the same speaker, or the nearest one there is, as XAudio2's default channel mapping describes.
 */
#include "xaudio2_private.h"

DWORD default_mask(UINT32 channels)
{
	enum {
		STEREO = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT,
		QUAD = STEREO | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT,
		FIVE_ONE = QUAD | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY,
	};
	static const DWORD masks[] = {0, SPEAKER_FRONT_CENTER, STEREO, STEREO | SPEAKER_LOW_FREQUENCY, QUAD, QUAD | SPEAKER_LOW_FREQUENCY,
		FIVE_ONE, FIVE_ONE | SPEAKER_BACK_CENTER, FIVE_ONE | SPEAKER_SIDE_LEFT | SPEAKER_SIDE_RIGHT};
	return channels < ARRAYSIZE(masks) ? masks[channels] : 0;
}

/* The place of a speaker among the channels of a mask, or -1. */
static int speaker_channel(DWORD mask, DWORD speaker)
{
	if (!(mask & speaker))
		return -1;
	int index = 0;
	for (DWORD bit = 1; bit < speaker; bit <<= 1)
		index += (mask & bit) != 0;
	return index;
}

/* The nearest speakers on the left and the right side for a speaker the destination lacks: the side ones fold to the front of their side,
 * the centre ones to both fronts, and the LFE has none. */
static void nearest(DWORD speaker, DWORD *left, DWORD *right)
{
	static const DWORD lefts = SPEAKER_FRONT_LEFT | SPEAKER_BACK_LEFT | SPEAKER_FRONT_LEFT_OF_CENTER | SPEAKER_SIDE_LEFT |
		SPEAKER_TOP_FRONT_LEFT | SPEAKER_TOP_BACK_LEFT;
	static const DWORD rights = SPEAKER_FRONT_RIGHT | SPEAKER_BACK_RIGHT | SPEAKER_FRONT_RIGHT_OF_CENTER | SPEAKER_SIDE_RIGHT |
		SPEAKER_TOP_FRONT_RIGHT | SPEAKER_TOP_BACK_RIGHT;
	*left = speaker & (lefts | ~(lefts | rights | SPEAKER_LOW_FREQUENCY)) ? SPEAKER_FRONT_LEFT : 0;
	*right = speaker & (rights | ~(lefts | rights | SPEAKER_LOW_FREQUENCY)) ? SPEAKER_FRONT_RIGHT : 0;
}

static void default_matrix(const voice *from, const voice *to, float *matrix)
{
	const UINT32 sources = from->channels, targets = to->channels;
	memset(matrix, 0, sources * targets * sizeof *matrix);
	for (UINT32 source = 0; source < sources; ++source) {
		DWORD speaker = 0, left, right;
		for (DWORD bit = 1, seen = 0; bit && !speaker; bit <<= 1)
			if ((from->mask & bit) && seen++ == source)
				speaker = bit;
		if (targets == 1) {
			matrix[source] = 1;
			continue;
		}
		const int same = sources == 1 ? -1 : speaker_channel(to->mask, speaker);
		if (same >= 0) {
			matrix[same * sources + source] = 1;
			continue;
		}
		if (sources == 1)
			left = SPEAKER_FRONT_LEFT, right = SPEAKER_FRONT_RIGHT;
		else if (!speaker)
			left = right = 0;
		else
			nearest(speaker, &left, &right);
		const int at_left = speaker_channel(to->mask, left), at_right = speaker_channel(to->mask, right);
		if (at_left >= 0)
			matrix[at_left * sources + source] = 1;
		if (at_right >= 0)
			matrix[at_right * sources + source] = 1;
		if (at_left < 0 && at_right < 0 && source < targets && speaker != SPEAKER_LOW_FREQUENCY)
			matrix[source * sources + source] = 1;
	}
}

static BOOL sends_to(const voice *from, const voice *to)
{
	for (UINT32 index = 0; index < from->sends; ++index)
		if (from->outputs[index].target == to)
			return TRUE;
	return FALSE;
}
