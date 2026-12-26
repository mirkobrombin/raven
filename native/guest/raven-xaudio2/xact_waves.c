/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A wave of XACT: one source voice that plays the samples of a bank, all at once from memory, or a piece at a time from a file. */
#include "xact_private.h"
#include <math.h>

#define SECTOR 2048u
#define LEAST_PIECE 0x4000u
#define MOST_RATIO 4.0f
#define CENTS_IN_OCTAVE 1200.0f
/* What the block of a format of eight bits leaves out for ADPCM. */
#define ADPCM_HEADER 22
#define COEFFICIENTS 7

static const float filter_open = 1;

/* The methods of the voices as XAudio2 2.9 has them, whichever version the program's engine is of. */
#define VOICE(self, method, ...) source_voice_vtbl.method((self)->voice, ##__VA_ARGS__)

static xact_wave *wave_of(xact_wave_face *face) { return CONTAINING_RECORD(face, xact_wave, face); }
static xact_wave *of_callback(IXAudio2VoiceCallback *callback) { return CONTAINING_RECORD(callback, xact_wave, callback); }

/* ---- formats ---- */

typedef struct adpcm_format {
	WAVEFORMATEX format;
	WORD samples, count;
	short pairs[COEFFICIENTS][2];
} adpcm_format;

static UINT32 block_bytes(xact_wave_format format)
{
	return FORMAT_KIND(format) == WAVE_ADPCM ? (FORMAT_BLOCK(format) + ADPCM_HEADER) * FORMAT_CHANNELS(format) : FORMAT_CHANNELS(format) << FORMAT_WIDE(format);
}

static UINT32 block_samples(xact_wave_format format) { return FORMAT_KIND(format) == WAVE_ADPCM ? (FORMAT_BLOCK(format) + ADPCM_HEADER - 6) * 2 : 1; }

UINT32 wave_length(const xact_entry *entry)
{
	const UINT32 bytes = block_bytes(entry->format);
	if (entry->duration >> 4)
		return entry->duration >> 4;
	return bytes && FORMAT_KIND(entry->format) != WAVE_WMA ? entry->play.length / bytes * block_samples(entry->format) : 0;
}

/* The five low bits of the block of a wave of WMA choose the one, the others the other. */
static const WORD wma_blocks[] = {929, 1487, 1280, 2230, 8917, 8192, 4459, 5945, 2304, 1536, 1485, 1008, 2731, 4096, 6827, 5462, 1280};
static const WORD wma_rates[] = {12000, 24000, 4000, 6000, 8000, 20000, 2500};

UINT32 wma_block_code(UINT32 block, UINT32 rate)
{
	for (UINT32 at = 0; at < ARRAYSIZE(wma_blocks); ++at)
		for (UINT32 number = 0; number < ARRAYSIZE(wma_rates) && wma_blocks[at] == block; ++number)
			if (wma_rates[number] == rate)
				return at | number << 5;
	return XACT_NONE;
}

UINT32 wma_packets(const xact_entry *entry)
{
	const UINT32 block = FORMAT_BLOCK(entry->format) & 0x1f;
	return FORMAT_KIND(entry->format) == WAVE_WMA && block < ARRAYSIZE(wma_blocks) ? entry->play.length / wma_blocks[block] : 0;
}

static HRESULT give_format(xact_wave_format from, adpcm_format *out)
{
	static const short pairs[COEFFICIENTS][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
	WAVEFORMATEX *const made = &out->format;
	const UINT32 block = FORMAT_BLOCK(from);
	memset(out, 0, sizeof *out);
	made->nChannels = FORMAT_CHANNELS(from);
	made->nSamplesPerSec = FORMAT_RATE(from);
	made->nBlockAlign = (WORD)block_bytes(from);
	switch (FORMAT_KIND(from)) {
	case WAVE_PCM:
		made->wFormatTag = WAVE_FORMAT_PCM;
		made->wBitsPerSample = 8 << FORMAT_WIDE(from);
		made->nAvgBytesPerSec = made->nBlockAlign * made->nSamplesPerSec;
		return S_OK;
	case WAVE_ADPCM:
		made->wFormatTag = WAVE_FORMAT_ADPCM;
		made->wBitsPerSample = 4;
		made->cbSize = sizeof *out - sizeof *made;
		out->samples = (WORD)block_samples(from);
		out->count = COEFFICIENTS;
		memcpy(out->pairs, pairs, sizeof pairs);
		made->nAvgBytesPerSec = made->nSamplesPerSec / out->samples * made->nBlockAlign;
		return S_OK;
	case WAVE_WMA:
		if ((block & 0x1f) >= ARRAYSIZE(wma_blocks) || block >> 5 >= ARRAYSIZE(wma_rates))
			return XACT_INVALID_DATA;
		made->wFormatTag = FORMAT_WIDE(from) ? WAVE_FORMAT_WMAUDIO3 : WAVE_FORMAT_WMAUDIO2;
		made->wBitsPerSample = 16;
		made->nBlockAlign = wma_blocks[block & 0x1f];
		made->nAvgBytesPerSec = wma_rates[block >> 5];
		return S_OK;
	default:
		/* The format of the console's own decoder. */
		return E_NOTIMPL;
	}
}

/* ---- marks of the audio thread ---- */

static void WINAPI told_pass(IXAudio2VoiceCallback *callback, UINT32 bytes) {}
static void WINAPI told_nothing(IXAudio2VoiceCallback *callback) {}
static void WINAPI told_end(IXAudio2VoiceCallback *callback) { InterlockedExchange(&of_callback(callback)->ended, TRUE); }
static void WINAPI told_buffer(IXAudio2VoiceCallback *callback, void *context) {}
static void WINAPI told_done(IXAudio2VoiceCallback *callback, void *context) { InterlockedIncrement(&of_callback(callback)->pieces_done); }
static void WINAPI told_loop(IXAudio2VoiceCallback *callback, void *context) { InterlockedIncrement(&of_callback(callback)->looped); }
static void WINAPI told_error(IXAudio2VoiceCallback *callback, void *context, HRESULT error) { InterlockedExchange(&of_callback(callback)->ended, TRUE); }
static IXAudio2VoiceCallbackVtbl callback_calls = {told_pass, told_nothing, told_end, told_buffer, told_done, told_loop, told_error};

/* ---- the samples ---- */

static void loop_of(const xact_entry *entry, UINT32 *start, UINT32 *end)
{
	const UINT32 length = wave_length(entry);
	*start = entry->loop.length && entry->loop.offset < length ? entry->loop.offset : 0;
	*end = entry->loop.length && entry->loop.length < length - *start ? *start + entry->loop.length : length;
}

/* All of the wave as one buffer. */
static HRESULT submit_whole(xact_wave *self, const BYTE *data, UINT32 offset)
{
	const xact_entry *const entry = &self->source.entry;
	const BOOL wma = FORMAT_KIND(entry->format) == WAVE_WMA;
	const UINT32 block = wma ? 1 : block_bytes(entry->format);
	XAUDIO2_BUFFER buffer = {.Flags = XAUDIO2_END_OF_STREAM, .pAudioData = data, .AudioBytes = entry->play.length / block * block};
	const XAUDIO2_BUFFER_WMA packets = {self->source.seek_table, self->source.seek_count};
	UINT32 length = wma && self->source.seek_count ? self->source.seek_table[self->source.seek_count - 1] / (2 * FORMAT_CHANNELS(entry->format)) :
		buffer.AudioBytes / block * block_samples(entry->format), start, end;
	if (wave_length(entry) && wave_length(entry) < length)
		length = wave_length(entry);
	if (offset >= length)
		return XACT_PAST_THE_END;
	buffer.PlayBegin = offset;
	buffer.PlayLength = length - offset;
	if (self->loops) {
		loop_of(entry, &start, &end);
		if (end > length)
			end = length;
		if (offset < end) {
			buffer.LoopBegin = start;
			buffer.LoopLength = end - start;
			buffer.LoopCount = self->loops == XACT_FOREVER ? XAUDIO2_LOOP_INFINITE : self->loops;
		}
	}
	return VOICE(self, SubmitSourceBuffer, &buffer, wma ? &packets : NULL);
}

static void end_wave(xact_wave *self)
{
	const BOOL played = self->state & (XACT_PLAYING | XACT_STOPPING);
	if (self->state & XACT_STOPPED)
		return;
	self->state = XACT_STOPPED | (self->state & XACT_PAUSED);
	VOICE(self, Stop, 0, XAUDIO2_COMMIT_NOW);
	VOICE(self, FlushSourceBuffers);
	if (played)
		tell_wave(self, NOTICE_WAVE_STOP);
}

/* The sectors of the file that hold the next piece. Where the wave is counts samples, and a piece whole blocks of them. */
static void begin_reading(xact_wave *self)
{
	wave_reading *const reading = self->reading;
	const xact_entry *const entry = &self->source.entry;
	wave_piece *const piece = reading->pieces + reading->next % PIECES;
	UINT32 from = 0, bytes = entry->play.length;
	if (!reading->whole) {
		const UINT32 block = block_bytes(entry->format);
		from = reading->at / block_samples(entry->format) * block;
		bytes = min(reading->piece_size, entry->play.length - min(from, entry->play.length));
		bytes -= bytes % block;
	}
	const UINT64 place = (UINT64)self->source.file_offset + from;
	reading->lead = (UINT32)(place % SECTOR);
	reading->wanted = bytes;
	const UINT32 size = (reading->lead + bytes + SECTOR - 1) / SECTOR * SECTOR;
	const HANDLE told = reading->state.hEvent;
	if (!bytes || (!piece->memory && !(piece->memory = VirtualAlloc(NULL, (reading->whole ? bytes : reading->piece_size) + 2 * SECTOR, MEM_COMMIT, PAGE_READWRITE)))) {
		reading->finished = TRUE;
		InterlockedExchange(&self->ended, TRUE);
		return;
	}
	reading->state = (OVERLAPPED){.Offset = (DWORD)(place - reading->lead), .OffsetHigh = (DWORD)((place - reading->lead) >> 32), .hEvent = told};
	ResetEvent(told);
	DWORD done;
	if (self->engine->read_file(self->source.file, piece->memory, size, &done, &reading->state) || GetLastError() == ERROR_IO_PENDING)
		reading->under_way = TRUE;
	else {
		reading->finished = TRUE;
		InterlockedExchange(&self->ended, TRUE);
	}
}

static HRESULT submit_piece(xact_wave *self, const BYTE *data)
{
	wave_reading *const reading = self->reading;
	const xact_entry *const entry = &self->source.entry;
	const UINT32 each = block_samples(entry->format), first = reading->at / each * each, length = wave_length(entry);
	UINT32 start, end, last = first + reading->wanted / block_bytes(entry->format) * each;
	loop_of(entry, &start, &end);
	if (!self->loops_left || reading->at >= end)
		end = length;
	XAUDIO2_BUFFER buffer = {.pAudioData = data, .AudioBytes = reading->wanted, .PlayBegin = reading->at - first};
	if (last > end)
		last = end;
	/* A file that ends before the wave should does end it. */
	const BOOL short_file = reading->wanted < reading->piece_size && last < end;
	buffer.PlayLength = last - reading->at;
	reading->at = last;
	if (last == end || short_file) {
		if (self->loops_left) {
			reading->at = start;
			if (self->loops_left != XACT_FOREVER)
				--self->loops_left;
		} else {
			reading->finished = TRUE;
			buffer.Flags = XAUDIO2_END_OF_STREAM;
		}
	}
	return VOICE(self, SubmitSourceBuffer, &buffer, NULL);
}

static void go_on_reading(xact_wave *self)
{
	wave_reading *const reading = self->reading;
	DWORD done;
	if (reading->under_way) {
		if (!self->engine->read_result(self->source.file, &reading->state, &done, FALSE)) {
			if (GetLastError() == ERROR_IO_INCOMPLETE || GetLastError() == ERROR_IO_PENDING)
				return;
			done = 0;
		}
		reading->under_way = FALSE;
		const BYTE *const data = reading->pieces[reading->next % PIECES].memory + reading->lead;
		HRESULT status = done < reading->lead + reading->wanted ? XACT_READ_FAILED : reading->whole ? submit_whole(self, data, reading->at) : submit_piece(self, data);
		if (reading->whole || FAILED(status))
			reading->finished = TRUE;
		if (FAILED(status)) {
			InterlockedExchange(&self->ended, TRUE);
			return;
		}
		++reading->next;
		if (self->state & XACT_PREPARING) {
			self->state = (self->state & ~XACT_PREPARING) | XACT_PREPARED;
			tell_wave(self, NOTICE_WAVE_PREPARED);
		}
	}
	if (!reading->finished && reading->next - (UINT32)self->pieces_done < PIECES)
		begin_reading(self);
}

/* ---- what others do with it ---- */

HRESULT make_wave(xact_engine *engine, const wave_source *source, xact_wave_bank *bank, UINT32 index, UINT32 flags, UINT32 offset, BYTE loops, BOOL filtered, BOOL reverberant, xact_wave **out)
{
	adpcm_format format;
	XAUDIO2_SEND_DESCRIPTOR to[2] = {{0, &engine->mastering->iface.voice}, {0, (IXAudio2Voice *)engine->reverb}};
	const XAUDIO2_VOICE_SENDS sends = {reverberant && engine->reverb ? 2 : 1, to};
	HRESULT status = give_format(source->entry.format, &format);
	if (FAILED(status))
		return status;
	if (FORMAT_KIND(source->entry.format) == WAVE_WMA && !source->seek_table)
		return XACT_INVALID_DATA;
	xact_wave *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->face.calls = &wave_calls;
	made->callback.lpVtbl = &callback_calls;
	made->engine = engine;
	made->bank = bank;
	made->index = (WORD)index;
	made->source = *source;
	made->flags = flags;
	made->loops = made->loops_left = loops;
	made->volume = 1;
	made->state = XACT_PREPARED;
	if (flags & XACT_UNITS_MS)
		offset = (UINT32)((UINT64)offset * FORMAT_RATE(source->entry.format) / 1000);
	if (offset && wave_length(&source->entry) && offset >= wave_length(&source->entry)) {
		HeapFree(GetProcessHeap(), 0, made);
		return XACT_PAST_THE_END;
	}
	status = IXAudio2_CreateSourceVoice(&engine->audio->IXAudio2_iface, &made->voice, &format.format, filtered ? XAUDIO2_VOICE_USEFILTER : 0, MOST_RATIO, &made->callback, &sends, NULL);
	if (SUCCEEDED(status) && source->data)
		status = submit_whole(made, source->data, offset);
	else if (SUCCEEDED(status)) {
		if (!(made->reading = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made->reading)))
			status = E_OUTOFMEMORY;
		else {
			const UINT32 block = block_bytes(source->entry.format), second = format.format.nAvgBytesPerSec;
			made->state = XACT_PREPARING;
			made->reading->at = offset;
			made->reading->whole = FORMAT_KIND(source->entry.format) == WAVE_WMA;
			made->reading->piece_size = (max(second / 4, LEAST_PIECE) + block - 1) / block * block;
			made->reading->state.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
			begin_reading(made);
		}
	}
	if (FAILED(status)) {
		if (made->voice)
			VOICE(made, DestroyVoice);
		HeapFree(GetProcessHeap(), 0, made);
		return status;
	}
	made->next = engine->waves;
	engine->waves = made;
	*out = made;
	return S_OK;
}

void destroy_wave(xact_wave *gone)
{
	xact_engine *const engine = gone->engine;
	wave_reading *const reading = gone->reading;
	xact_wave **at = &engine->waves;
	DWORD done;
	end_wave(gone);
	tell_wave(gone, NOTICE_WAVE_DESTROYED);
	while (*at && *at != gone)
		at = &(*at)->next;
	if (*at)
		*at = gone->next;
	VOICE(gone, DestroyVoice);
	if (reading) {
		if (reading->under_way)
			engine->read_result(gone->source.file, &reading->state, &done, TRUE);
		for (UINT32 piece = 0; piece < PIECES; ++piece)
			if (reading->pieces[piece].memory)
				VirtualFree(reading->pieces[piece].memory, 0, MEM_RELEASE);
		CloseHandle(reading->state.hEvent);
		HeapFree(GetProcessHeap(), 0, reading);
	}
	HeapFree(GetProcessHeap(), 0, gone->managed);
	HeapFree(GetProcessHeap(), 0, gone);
}

void play_wave(xact_wave *self)
{
	if (self->state & (XACT_PLAYING | XACT_STOPPED))
		return;
	self->state = (self->state & ~XACT_PREPARED) | XACT_PLAYING;
	if (!(self->state & XACT_PAUSED))
		VOICE(self, Start, 0, XAUDIO2_COMMIT_NOW);
	tell_wave(self, NOTICE_WAVE_PLAY);
}

/* A wave that may take its time plays to the end of its loop, and then what comes after. */
void stop_wave(xact_wave *self, BOOL at_once)
{
	if (self->state & XACT_STOPPED)
		return;
	if (at_once || !(self->state & XACT_PLAYING) || self->state & XACT_PAUSED) {
		end_wave(self);
		return;
	}
	self->loops_left = 0;
	VOICE(self, ExitLoop, XAUDIO2_COMMIT_NOW);
	self->state |= XACT_STOPPING;
}

void pause_wave(xact_wave *self, BOOL pause)
{
	if (pause) {
		self->state |= XACT_PAUSED;
		VOICE(self, Stop, 0, XAUDIO2_COMMIT_NOW);
	} else {
		self->state &= ~XACT_PAUSED;
		if (self->state & XACT_PLAYING)
			VOICE(self, Start, 0, XAUDIO2_COMMIT_NOW);
	}
}

void set_wave_sound(xact_wave *self, float volume, float pitch)
{
	VOICE(self, SetVolume, volume, XAUDIO2_COMMIT_NOW);
	const float ratio = powf(2, pitch / CENTS_IN_OCTAVE);
	VOICE(self, SetFrequencyRatio, ratio > MOST_RATIO ? MOST_RATIO : ratio, XAUDIO2_COMMIT_NOW);
}

/* A program may give the matrix of one channel for a wave of several, or the other way round. */
HRESULT set_wave_matrix(xact_wave *self, UINT32 from, UINT32 to, const float *matrix)
{
	float made[XAUDIO2_MAX_AUDIO_CHANNELS * 8];
	const UINT32 channels = FORMAT_CHANNELS(self->source.entry.format);
	if (to > XAUDIO2_MAX_AUDIO_CHANNELS)
		return E_INVALIDARG;
	if (from != channels) {
		for (UINT32 out = 0; out < to; ++out) {
			float sum = 0;
			for (UINT32 in = 0; in < from; ++in)
				sum += matrix[out * from + in];
			for (UINT32 in = 0; in < channels; ++in)
				made[out * channels + in] = from < channels && from > 1 && in < from ? matrix[out * from + in] : sum / from;
		}
		matrix = made;
	}
	return VOICE(self, SetOutputMatrix, &self->engine->mastering->iface.voice, channels, to, matrix, XAUDIO2_COMMIT_NOW);
}

void set_wave_filter(xact_wave *self, BYTE type, float frequency, float q)
{
	const float rate = (float)self->engine->mastering->rate;
	XAUDIO2_FILTER_PARAMETERS filter = {(XAUDIO2_FILTER_TYPE)type, filter_open, 1};
	if (frequency * 6 < rate)
		filter.Frequency = 2 * sinf(3.14159265f * frequency / rate);
	if (q > 0)
		filter.OneOverQ = min(1 / q, XAUDIO2_MAX_FILTER_ONEOVERQ);
	VOICE(self, SetFilterParameters, &filter, XAUDIO2_COMMIT_NOW);
}

void set_wave_reverb(xact_wave *self, float level)
{
	float matrix[8];
	const UINT32 channels = FORMAT_CHANNELS(self->source.entry.format);
	for (UINT32 at = 0; at < channels; ++at)
		matrix[at] = level / channels;
	if (self->engine->reverb)
		VOICE(self, SetOutputMatrix, (IXAudio2Voice *)self->engine->reverb, channels, 1, matrix, XAUDIO2_COMMIT_NOW);
}

void move_wave(xact_wave *self)
{
	if (self->state & XACT_STOPPED)
		return;
	if (self->reading && !self->reading->finished)
		go_on_reading(self);
	for (; self->loops_told < (UINT32)self->looped; ++self->loops_told)
		tell_wave(self, NOTICE_WAVE_LOOPED);
	if (self->ended)
		end_wave(self);
}

/* ---- its calls ---- */

#define BEGIN xact_wave *const self = wave_of(face); xact_engine *const engine = self->engine; EnterCriticalSection(&engine->lock)
#define END LeaveCriticalSection(&engine->lock)

static HRESULT WINAPI wave_destroy(xact_wave_face *face)
{
	BEGIN;
	destroy_wave(self);
	END;
	return S_OK;
}

static HRESULT WINAPI wave_play(xact_wave_face *face)
{
	BEGIN;
	const HRESULT status = self->state & (XACT_PLAYING | XACT_STOPPING | XACT_STOPPED) ? XACT_INVALID_USAGE : S_OK;
	/* One held up before it played does not begin when it is let go on either. */
	if (SUCCEEDED(status) && !(self->state & XACT_PAUSED))
		play_wave(self);
	END;
	return status;
}

static HRESULT WINAPI wave_stop(xact_wave_face *face, DWORD flags)
{
	BEGIN;
	stop_wave(self, flags & XACT_STOP_IMMEDIATE);
	END;
	return S_OK;
}

static HRESULT WINAPI wave_pause(xact_wave_face *face, BOOL pause)
{
	BEGIN;
	pause_wave(self, pause);
	END;
	return S_OK;
}

static HRESULT WINAPI wave_state(xact_wave_face *face, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	BEGIN;
	*out = self->state;
	END;
	return S_OK;
}

static HRESULT WINAPI wave_pitch(xact_wave_face *face, SHORT pitch)
{
	BEGIN;
	self->pitch = max(-1200, min(1200, pitch));
	set_wave_sound(self, self->volume, self->pitch);
	END;
	return S_OK;
}

static HRESULT WINAPI wave_volume(xact_wave_face *face, float volume)
{
	BEGIN;
	self->volume = max(0, min(XAUDIO2_MAX_VOLUME_LEVEL, volume));
	set_wave_sound(self, self->volume, self->pitch);
	END;
	return S_OK;
}

static HRESULT WINAPI wave_matrix(xact_wave_face *face, UINT32 from, UINT32 to, const float *matrix)
{
	if (!matrix)
		return E_INVALIDARG;
	if (!from || from > 8)
		return E_FAIL;
	BEGIN;
	const HRESULT status = to == engine->mastering->channels ? set_wave_matrix(self, from, to, matrix) : E_INVALIDARG;
	END;
	return status;
}

static HRESULT WINAPI wave_properties(xact_wave_face *face, xact_wave_instance_properties *out)
{
	if (!out)
		return E_INVALIDARG;
	BEGIN;
	memset(out, 0, sizeof *out);
	if (self->bank && self->bank->names)
		memcpy(out->wave.name, self->bank->names + self->index * WAVE_NAME, WAVE_NAME);
	out->wave.format = self->source.entry.format;
	out->wave.duration = wave_length(&self->source.entry);
	out->wave.loop = self->source.entry.loop;
	out->wave.streaming = self->reading != NULL;
	out->background = (self->flags & XACT_BACKGROUND_MUSIC) != 0;
	END;
	return S_OK;
}

const struct xact_wave_face_calls wave_calls = {wave_destroy, wave_play, wave_stop, wave_pause, wave_state, wave_pitch, wave_volume, wave_matrix, wave_properties};
