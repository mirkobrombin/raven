/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A codec between PCM and formats of its own, as the driver around it asks for one. Each library has one, `this_codec`. */
#pragma once
#include "../raven-msacm/driver.h"

typedef struct {
	/* The format that is not PCM, of which nothing but its first bytes is looked at. */
	WAVEFORMATEX packed;
	WORD channels, bits;
	/* The frames of a block and the bytes of one, packed and not. */
	DWORD rate, frames, packed_bytes, plain_bytes;
	void *state;
} conversion;

typedef struct {
	WORD tag, size;
	const WCHAR *name;
} codec_tag;

typedef struct {
	const WCHAR *name, *description, *copyright, *features;
	/* Who made it: 1 and version 4 where there is a zero. */
	WORD maker, product;
	DWORD version;
	const codec_tag *tags;
	int tag_count;
	/* The rates of the standard formats, and which PCM it takes. */
	const DWORD *rates;
	int rate_count;
	WORD most_channels;
	BOOL eight_bits;
	/* Makes the format for a kind of sound, and says whether one is right. A codec that makes none only unpacks, and has no standard formats. */
	void (*describe)(WAVEFORMATEX *out, WORD tag, WORD channels, DWORD rate);
	BOOL (*right)(const WAVEFORMATEX *format);
	DWORD (*frames)(const WAVEFORMATEX *format);
	/* The bytes of a block where the format does not have them as its alignment. */
	DWORD (*packed_size)(const WAVEFORMATEX *format);
	DWORD state_size;
	void (*reset)(conversion *self);
	void (*close)(conversion *self);
	/* The text for a format, where the manager's own does not do. */
	void (*name_format)(const WAVEFORMATEX *format, WCHAR *out);
	/* For sounds that are no row of like blocks: whether it makes this PCM of that sound, and the whole of a turn in place of `unpack`. */
	BOOL (*unpacks_to)(const WAVEFORMATEX *packed, const WAVEFORMATEX *plain);
	LRESULT (*feed)(conversion *self, acm_stream_header *about);
	/* A block, of which fewer frames or bytes than it has may be there; what comes back is how many bytes were made. */
	DWORD (*pack)(conversion *self, const SHORT *in, BYTE *out);
	DWORD (*unpack)(conversion *self, const BYTE *in, DWORD size, SHORT *out);
	/* How many frames at the start of a block a sound of eight bits in one channel goes without. */
	DWORD dropped;
} codec;

extern const codec this_codec;

/* The most frames of a block a codec here has to deal with, in all its channels. */
#define MOST_SAMPLES 65536

static inline int limited(int value) { return value < -32768 ? -32768 : value > 32767 ? 32767 : value; }
static inline SHORT word_at(const BYTE *at) { return (SHORT)(at[0] | at[1] << 8); }
static inline void put_word(BYTE *at, int value) { at[0] = (BYTE)value, at[1] = (BYTE)(value >> 8); }
