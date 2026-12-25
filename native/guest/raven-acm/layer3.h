/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * MPEG audio of the third layer: frames read one after the other, each of which lends bits to the ones after it. */
#pragma once
#include <windows.h>

typedef struct {
	DWORD size, rate, bitrate;
	/* The number of sounds in each channel. */
	int count, channels;
	/* 0 for MPEG 1, and 1 and 2 for the halved and the quartered rates of MPEG 2 and 2.5. */
	int halved, rate_index;
	BOOL checked, middle_side, intensity;
} layer3_frame;

enum { LAYER3_MOST = 1152 * 2, LAYER3_FRAME = 1441, LAYER3_LENT = 511 };

typedef struct {
	BYTE lent[LAYER3_LENT + LAYER3_FRAME];
	int lent_size;
	float overlap[2][32][18], filter[2][1024];
	int filter_at;
} layer3;

void layer3_prepare(void);
/* What a frame's first four bytes say; false when they are none of a frame. */
BOOL layer3_read(const BYTE *at, layer3_frame *out);
/* The sounds of a whole frame, the channels in turn: every one, or with `skip` 2 or 4 every second or fourth, without the tones those cannot carry. A
 * frame whose bits are damaged or not all there is silent. */
void layer3_decode(layer3 *self, const layer3_frame *about, const BYTE *frame, int skip, SHORT *out);
