/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * MPEG layer 3, which is only read. A frame is made into sounds once something of the next one is there, or the program says that nothing follows. */
#include "layer3.h"
#include "codec.h"

#define HEAD 4

typedef struct {
	layer3 reader;
	/* What was given and not read yet. */
	BYTE *held;
	DWORD held_size, held_room;
	SHORT sounds[LAYER3_MOST];
} mpeg_state;

static BOOL mpeg_right(const WAVEFORMATEX *format)
{
	return format->cbSize >= MPEGLAYER3_WFX_EXTRA_BYTES && !format->wBitsPerSample && ((const MPEGLAYER3WAVEFORMAT *)format)->wID != MPEGLAYER3_ID_UNKNOWN;
}
static DWORD mpeg_frames(const WAVEFORMATEX *format) { return format->nSamplesPerSec < 32000 ? 576 : 1152; }
static DWORD mpeg_size(const WAVEFORMATEX *format) { return max(mpeg_frames(format) * format->nAvgBytesPerSec / format->nSamplesPerSec, 1); }

static BOOL mpeg_unpacks_to(const WAVEFORMATEX *packed, const WAVEFORMATEX *plain)
{
	const DWORD rate = packed->nSamplesPerSec, wanted = plain->nSamplesPerSec;
	return plain->nChannels <= packed->nChannels && (wanted == rate || wanted == rate / 2 || wanted == rate / 4);
}

static void mpeg_reset(conversion *self)
{
	mpeg_state *const state = self->state;
	layer3_prepare();
	memset(&state->reader, 0, sizeof state->reader);
	state->held_size = 0;
}
static void mpeg_close(conversion *self)
{
	mpeg_state *const state = self->state;
	if (state->held)
		HeapFree(GetProcessHeap(), 0, state->held);
}

static BOOL hold(mpeg_state *state, const BYTE *from, DWORD count)
{
	if (count > state->held_room - state->held_size) {
		const DWORD room = state->held_size + count;
		BYTE *const more = room < count ? NULL : state->held ? HeapReAlloc(GetProcessHeap(), 0, state->held, room) : HeapAlloc(GetProcessHeap(), 0, room);
		if (!more)
			return FALSE;
		state->held = more;
		state->held_room = room;
	}
	memcpy(state->held + state->held_size, from, count);
	state->held_size += count;
	return TRUE;
}

/* The next whole frame behind `at`, past what is none; its place, or -1 while more has to come. */
static int next_frame(const mpeg_state *state, DWORD at, BOOL last, layer3_frame *out)
{
	while (at + HEAD <= state->held_size && !layer3_read(state->held + at, out))
		++at;
	return at + HEAD <= state->held_size && at + out->size + !last <= state->held_size ? (int)at : -1;
}

static LRESULT mpeg_feed(conversion *self, acm_stream_header *about)
{
	mpeg_state *const state = self->state;
	const int skip = self->packed.nSamplesPerSec / self->rate;
	const BOOL last = (about->fdwConvert & ACM_STREAMCONVERTF_END) != 0;
	const DWORD wide = self->bits / 8;
	LRESULT status = MMSYSERR_NOERROR;
	DWORD read = 0;
	layer3_frame frame;
	if (!hold(state, about->pbSrc, about->cbSrcLength))
		return MMSYSERR_NOMEM;
	about->cbSrcLengthUsed = about->cbSrcLength;
	for (int at; !status && (at = next_frame(state, read, last, &frame)) >= 0;) {
		const BOOL fold = frame.channels > self->channels;
		const DWORD count = frame.count / skip * (fold ? 1 : frame.channels);
		if (about->cbDstLength - about->cbDstLengthUsed < count * wide)
			break;
		layer3_decode(&state->reader, &frame, state->held + at, skip, state->sounds);
		read = at + frame.size;
		for (DWORD index = 0; index < count; ++index) {
			const int value = fold ? (state->sounds[index * 2] + state->sounds[index * 2 + 1]) / 2 : state->sounds[index];
			BYTE *const out = about->pbDst + about->cbDstLengthUsed;
			if (wide == 2)
				put_word(out, value);
			else
				*out = (BYTE)((value >> 8) + 128);
			about->cbDstLengthUsed += wide;
		}
		/* A sound that is not what the format said ends here. */
		if (frame.rate != self->packed.nSamplesPerSec || frame.channels != self->packed.nChannels)
			status = ACMERR_NOTPOSSIBLE;
	}
	state->held_size -= read;
	memmove(state->held, state->held + read, state->held_size);
	return status;
}

/* "128 kBit/s, 44,100 Hz, Stereo" */
static void mpeg_name(const WAVEFORMATEX *format, WCHAR *out)
{
	wsprintfW(out, L"%d kBit/s, %d,%03d Hz, %s", (int)(format->nAvgBytesPerSec / 125), (int)(format->nSamplesPerSec / 1000), (int)(format->nSamplesPerSec % 1000), format->nChannels == 1 ? L"Mono" : L"Stereo");
}

static const codec_tag tags[] = {{WAVE_FORMAT_MPEGLAYER3, sizeof(MPEGLAYER3WAVEFORMAT), L"MPEG Layer-3"}};
static const DWORD rates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};
const codec this_codec = {.name = L"MPEG Layer-3 Codec ", .description = L"MPEG Layer-3 Codec (decode only)", .maker = 172, .product = 9, .version = 0x1090191,
	.tags = tags, .tag_count = 1, .rates = rates, .rate_count = ARRAYSIZE(rates), .most_channels = 2, .eight_bits = TRUE, .right = mpeg_right, .frames = mpeg_frames, .packed_size = mpeg_size,
	.state_size = sizeof(mpeg_state), .reset = mpeg_reset, .close = mpeg_close, .name_format = mpeg_name, .unpacks_to = mpeg_unpacks_to, .feed = mpeg_feed};
