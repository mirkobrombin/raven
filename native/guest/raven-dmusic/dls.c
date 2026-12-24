/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: waves and the collections of downloadable sounds (DLS) that hold them. */
#include "music.h"

/* ---- waves ---- */

void drop_sound(sound *sound)
{
	if (sound && !InterlockedDecrement(&sound->references)) {
		LocalFree(sound->samples);
		LocalFree(sound);
	}
}

/* 655360 units are a decibel, and 6.02 decibels are twice as loud a signal. */
static float gain_of(LONG units) { return power_of_two((float)units / 655360.0f / 6.0206f); }

/* The WSMP chunk: the note a wave is recorded at, how loud it is played and what is repeated of it. */
typedef struct {
	DWORD size;
	WORD unity;
	short tune;
	LONG attenuation;
	DWORD options, loops;
} wave_sample;

typedef struct {
	DWORD size, type, start, length;
} wave_loop;

static BOOL read_sample(const chunk *from, wave_sample *out, wave_loop *loop)
{
	read_struct(from, out, sizeof *out);
	memset(loop, 0, sizeof *loop);
	if (from->size < sizeof *out)
		return FALSE;
	if (out->loops && out->size <= from->size && from->size - out->size >= sizeof *loop)
		memcpy(loop, from->data + out->size, sizeof *loop);
	return TRUE;
}

sound *read_sound(const chunk *wave)
{
	PCMWAVEFORMAT format;
	wave_sample sample;
	wave_loop loop;
	chunk part;
	sound *made;
	UINT index, count;
	if (!find_chunk(wave, mmioFOURCC('f', 'm', 't', ' '), 0, &part))
		return NULL;
	read_struct(&part, &format, sizeof format);
	if (format.wf.wFormatTag == WAVE_FORMAT_EXTENSIBLE && part.size >= sizeof(WAVEFORMATEXTENSIBLE))
		memcpy(&format.wf.wFormatTag, part.data + FIELD_OFFSET(WAVEFORMATEXTENSIBLE, SubFormat), sizeof(WORD));
	if (format.wf.wFormatTag != WAVE_FORMAT_PCM || (format.wBitsPerSample != 8 && format.wBitsPerSample != 16) || !format.wf.nChannels ||
		format.wf.nChannels > 2 || !format.wf.nSamplesPerSec || !find_chunk(wave, mmioFOURCC('d', 'a', 't', 'a'), 0, &part))
		return NULL;
	if (!(made = LocalAlloc(LPTR, sizeof *made)))
		return NULL;
	made->references = 1;
	made->rate = format.wf.nSamplesPerSec;
	made->channels = format.wf.nChannels;
	made->frames = part.size / (made->channels * (format.wBitsPerSample / 8));
	made->unity = 60;
	made->gain = 1;
	count = made->frames * made->channels;
	if (!(made->samples = LocalAlloc(LMEM_FIXED, (SIZE_T)(count + 1) * sizeof(short)))) {
		drop_sound(made);
		return NULL;
	}
	if (format.wBitsPerSample == 16)
		memcpy(made->samples, part.data, count * sizeof(short));
	else
		for (index = 0; index < count; ++index)
			made->samples[index] = (short)((part.data[index] - 128) * 256);
	if (find_chunk(wave, mmioFOURCC('w', 's', 'm', 'p'), 0, &part) && read_sample(&part, &sample, &loop)) {
		made->unity = (BYTE)min(sample.unity, 127);
		made->tune = sample.tune;
		made->gain = gain_of(sample.attenuation);
		if (loop.start < made->frames) {
			made->loop_start = loop.start;
			made->loop_length = min(loop.length, made->frames - loop.start);
		}
	}
	return made;
}

/* ---- articulation ---- */

/* The connections of a DLS file that shape a note: a number that comes from nowhere (source 0) and goes to a part of the envelope. */
enum { to_pan = 0x0004, to_attack = 0x0206, to_decay = 0x0207, to_release = 0x0209, to_sustain = 0x020a };

typedef struct {
	WORD source, control, destination, transform;
	LONG scale;
} connection;

/* Times are cents of an octave of seconds, in 65536ths; the lowest number is no time at all. */
static float seconds_of(LONG scale) { return scale == (LONG)0x80000000 ? 0 : power_of_two((float)scale / (65536.0f * 1200.0f)); }

static void read_shape(const chunk *list, shape *out)
{
	chunk part;
	DWORD at = 0;
	while (next_chunk(list, &at, &part)) {
		DWORD header[2], index;
		if ((part.name != mmioFOURCC('a', 'r', 't', '1') && part.name != mmioFOURCC('a', 'r', 't', '2')) || part.size < sizeof header)
			continue;
		memcpy(header, part.data, sizeof header);
		for (index = 0; index < header[1] && header[0] <= part.size && part.size - header[0] >= (index + 1) * sizeof(connection); ++index) {
			connection joined;
			memcpy(&joined, part.data + header[0] + index * sizeof joined, sizeof joined);
			if (joined.source || joined.control)
				continue;
			switch (joined.destination) {
			case to_pan: out->pan = max(-1.0f, min(1.0f, (float)joined.scale / (65536.0f * 500.0f))); break;
			case to_attack: out->attack = seconds_of(joined.scale); break;
			case to_decay: out->decay = seconds_of(joined.scale); break;
			case to_release: out->release = seconds_of(joined.scale); break;
			case to_sustain: out->sustain = max(0.0f, min(1.0f, (float)joined.scale / (65536.0f * 1000.0f))); break;
			}
		}
	}
}

/* ---- instruments ---- */

void drop_instrument(instrument *instrument)
{
	DWORD index;
	if (!instrument || InterlockedDecrement(&instrument->references))
		return;
	for (index = 0; index < instrument->count; ++index)
		drop_sound(instrument->regions[index].sound);
	LocalFree(instrument);
}

static DWORD count_lists(const chunk *parent, FOURCC type)
{
	chunk part;
	DWORD at = 0, count = 0;
	while (next_chunk(parent, &at, &part))
		count += part.name == FOURCC_LIST && part.type == type;
	return count;
}

static BOOL read_region(const chunk *list, sound *const *sounds, DWORD count, const shape *usual, region *out)
{
	struct { WORD low, high, softest, loudest, options, group; } header;
	struct { WORD options, phase; DWORD channel, index; } link;
	wave_sample sample;
	wave_loop loop;
	chunk part;
	if (!find_chunk(list, mmioFOURCC('r', 'g', 'n', 'h'), 0, &part))
		return FALSE;
	read_struct(&part, &header, sizeof header);
	if (!find_chunk(list, mmioFOURCC('w', 'l', 'n', 'k'), 0, &part))
		return FALSE;
	read_struct(&part, &link, sizeof link);
	if (link.index >= count || !sounds[link.index])
		return FALSE;
	out->low = (BYTE)min(header.low, 127);
	out->high = (BYTE)min(header.high, 127);
	out->softest = (BYTE)min(header.softest, 127);
	out->loudest = header.loudest ? (BYTE)min(header.loudest, 127) : 127;
	out->group = header.group;
	out->sound = sounds[link.index];
	InterlockedIncrement(&out->sound->references);
	out->unity = out->sound->unity;
	out->tune = out->sound->tune;
	out->gain = out->sound->gain;
	out->loop_start = out->sound->loop_start;
	out->loop_length = out->sound->loop_length;
	if (find_chunk(list, mmioFOURCC('w', 's', 'm', 'p'), 0, &part) && read_sample(&part, &sample, &loop)) {
		out->unity = (BYTE)min(sample.unity, 127);
		out->tune = sample.tune;
		out->gain = gain_of(sample.attenuation);
		out->loop_start = min(loop.start, out->sound->frames);
		out->loop_length = min(loop.length, out->sound->frames - out->loop_start);
	}
	out->shape = *usual;
	if (find_chunk(list, FOURCC_LIST, mmioFOURCC('l', 'a', 'r', 't'), &part) || find_chunk(list, FOURCC_LIST, mmioFOURCC('l', 'a', 'r', '2'), &part))
		read_shape(&part, &out->shape);
	return TRUE;
}

/* The bank of a file as the byte of a patch that names it: the coarse number above the fine one, and drums at the top. */
static DWORD patch_of(DWORD bank, DWORD program) { return (bank & 0x80000000) | (bank & 0x7f7f) << 8 | (program & 0x7f); }
