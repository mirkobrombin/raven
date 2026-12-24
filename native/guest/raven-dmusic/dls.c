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

static instrument *read_instrument(const chunk *list, sound *const *sounds, DWORD count)
{
	struct { DWORD regions, bank, program; } header;
	shape usual = {.sustain = 1};
	instrument *made;
	chunk part, inner;
	DWORD at = 0, room;
	if (!find_chunk(list, mmioFOURCC('i', 'n', 's', 'h'), 0, &part))
		return NULL;
	read_struct(&part, &header, sizeof header);
	if (find_chunk(list, FOURCC_LIST, mmioFOURCC('l', 'a', 'r', 't'), &part) || find_chunk(list, FOURCC_LIST, mmioFOURCC('l', 'a', 'r', '2'), &part))
		read_shape(&part, &usual);
	if (!find_chunk(list, FOURCC_LIST, mmioFOURCC('l', 'r', 'g', 'n'), &part))
		return NULL;
	room = count_lists(&part, mmioFOURCC('r', 'g', 'n', ' ')) + count_lists(&part, mmioFOURCC('r', 'g', 'n', '2'));
	if (!(made = LocalAlloc(LPTR, sizeof *made + room * sizeof(region))))
		return NULL;
	made->references = 1;
	made->patch = patch_of(header.bank, header.program);
	while (next_chunk(&part, &at, &inner))
		if (inner.name == FOURCC_LIST && (inner.type == mmioFOURCC('r', 'g', 'n', ' ') || inner.type == mmioFOURCC('r', 'g', 'n', '2')))
			made->count += read_region(&inner, sounds, count, &usual, &made->regions[made->count]);
	if (find_chunk(list, FOURCC_LIST, mmioFOURCC('I', 'N', 'F', 'O'), &part) && find_chunk(&part, mmioFOURCC('I', 'N', 'A', 'M'), 0, &inner))
		made->name[MultiByteToWideChar(CP_ACP, 0, (const char *)inner.data, (int)inner.size, made->name, DMUS_MAX_NAME - 1)] = 0;
	return made;
}

/* ---- IDirectMusicInstrument ---- */

typedef struct {
	thing thing;
	instrument *held;
	DWORD patch;
} instrument_thing;

static HRESULT WINAPI instrument_patch(IDirectMusicInstrument *self, DWORD *out)
{
	return out ? (*out = ((instrument_thing *)self)->patch, S_OK) : E_POINTER;
}

static HRESULT WINAPI instrument_set_patch(IDirectMusicInstrument *self, DWORD patch)
{
	((instrument_thing *)self)->patch = patch;
	return S_OK;
}

static IDirectMusicInstrumentVtbl instrument_table = {IDENTITY(IDirectMusicInstrument), instrument_patch, instrument_set_patch};

static void destroy_instrument(thing *self) { drop_instrument(((instrument_thing *)self)->held); }

static const IID *const instrument_faces[] = {&IID_IDirectMusicInstrument, NULL};
static const kind instrument_kind = {.faces = instrument_faces, .destroy = destroy_instrument};

static HRESULT new_instrument(instrument *held, IDirectMusicInstrument **out)
{
	instrument_thing *const made = new_thing(sizeof *made, &instrument_kind, &instrument_table);
	if (!(*out = (IDirectMusicInstrument *)made))
		return E_OUTOFMEMORY;
	made->held = held;
	made->patch = held->patch;
	InterlockedIncrement(&held->references);
	return S_OK;
}

instrument *instrument_of(IDirectMusicInstrument *face)
{
	instrument_thing *const mine = known(face, &instrument_kind);
	return mine ? mine->held : NULL;
}

/* ---- IDirectMusicCollection ---- */

typedef struct {
	thing thing;
	DWORD count;
	instrument **instruments;
	/* The one of the General MIDI sounds, whose instruments have no regions. */
	BOOL general;
} collection;

static HRESULT WINAPI collection_get(IDirectMusicCollection *self, DWORD patch, IDirectMusicInstrument **out)
{
	const collection *const mine = (collection *)self;
	DWORD index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (index = 0; index < mine->count; ++index)
		if (mine->instruments[index]->patch == patch)
			return new_instrument(mine->instruments[index], out);
	return DMUS_E_INVALIDPATCH;
}

static HRESULT WINAPI collection_enumerate(IDirectMusicCollection *self, DWORD index, DWORD *patch, WCHAR *name, DWORD room)
{
	const collection *const mine = (collection *)self;
	if (!patch)
		return E_POINTER;
	if (index >= mine->count)
		return S_FALSE;
	*patch = mine->instruments[index]->patch;
	if (name && room) {
		lstrcpynW(name, mine->instruments[index]->name, (int)room);
		if ((DWORD)lstrlenW(mine->instruments[index]->name) >= room)
			return DMUS_S_STRING_TRUNCATED;
	}
	return S_OK;
}

static IDirectMusicCollectionVtbl collection_table = {IDENTITY(IDirectMusicCollection), collection_get, collection_enumerate};

static void empty_collection(collection *self)
{
	while (self->count)
		drop_instrument(self->instruments[--self->count]);
	LocalFree(self->instruments);
	self->instruments = NULL;
}

static void destroy_collection(thing *self) { empty_collection((collection *)self); }

/* The waves of the pool in the order of the table by which the regions name them. */
static sound **read_pool(const chunk *whole, DWORD *count)
{
	chunk table, pool, wave;
	DWORD header[2], index;
	sound **made;
	*count = 0;
	if (!find_chunk(whole, mmioFOURCC('p', 't', 'b', 'l'), 0, &table) || table.size < sizeof header ||
		!find_chunk(whole, FOURCC_LIST, mmioFOURCC('w', 'v', 'p', 'l'), &pool))
		return NULL;
	memcpy(header, table.data, sizeof header);
	if (header[0] > table.size)
		return NULL;
	header[1] = min(header[1], (table.size - header[0]) / 4);
	if (!(made = LocalAlloc(LPTR, (header[1] + 1) * sizeof *made)))
		return NULL;
	for (index = 0; index < header[1]; ++index) {
		DWORD offset;
		memcpy(&offset, table.data + header[0] + index * 4, sizeof offset);
		if (offset < pool.size && first_chunk(pool.data + offset, pool.size - offset, &wave))
			made[index] = read_sound(&wave);
	}
	*count = header[1];
	return made;
}

static HRESULT load_collection(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	collection *const mine = (collection *)self;
	chunk list, part;
	DWORD at = 0, count, room;
	sound **sounds;
	(void)loader;
	if (whole->name != FOURCC_RIFF || whole->type != mmioFOURCC('D', 'L', 'S', ' '))
		return DMUS_E_NOTADLSCOL;
	if (!find_chunk(whole, FOURCC_LIST, mmioFOURCC('l', 'i', 'n', 's'), &list))
		return DMUS_E_NOTADLSCOL;
	empty_collection(mine);
	room = count_lists(&list, mmioFOURCC('i', 'n', 's', ' '));
	if (!(mine->instruments = LocalAlloc(LPTR, (room + 1) * sizeof *mine->instruments)))
		return E_OUTOFMEMORY;
	sounds = read_pool(whole, &count);
	while (next_chunk(&list, &at, &part))
		if (part.name == FOURCC_LIST && part.type == mmioFOURCC('i', 'n', 's', ' ') &&
			(mine->instruments[mine->count] = read_instrument(&part, sounds, count)))
			++mine->count;
	while (count)
		drop_sound(sounds[--count]);
	LocalFree(sounds);
	return S_OK;
}

static const IID *const collection_faces[] = {&IID_IDirectMusicCollection, NULL};
static const kind collection_kind = {&CLSID_DirectMusicCollection, collection_faces, load_collection, destroy_collection, NULL};

HRESULT new_collection(REFIID iid, void **out) { return hand_out(new_thing(sizeof(collection), &collection_kind, &collection_table), iid, out); }

HRESULT default_collection(IDirectMusicCollection **out)
{
	collection *const made = new_thing(sizeof *made, &collection_kind, &collection_table);
	DWORD index;
	if (!(*out = (IDirectMusicCollection *)made))
		return E_OUTOFMEMORY;
	made->general = TRUE;
	made->thing.about.guidObject = GUID_DefaultGMCollection;
	made->thing.about.dwValidData |= DMUS_OBJ_OBJECT | DMUS_OBJ_LOADED;
	if (!(made->instruments = LocalAlloc(LPTR, 129 * sizeof *made->instruments)))
		return S_OK;
	for (index = 0; index < 129; ++index) {
		instrument *const one = LocalAlloc(LPTR, sizeof *one);
		if (!one)
			break;
		one->references = 1;
		/* The last one is the drum kit. */
		one->patch = index < 128 ? index : 0x80000000;
		wsprintfW(one->name, index < 128 ? L"Instrument %u" : L"Drums", (UINT)index + 1);
		made->instruments[made->count++] = one;
	}
	return S_OK;
}
