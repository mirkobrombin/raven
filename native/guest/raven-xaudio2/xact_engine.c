/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The engines of XACT 2.0 to 3.7: what a program begins with. It has the settings of a project, the XAudio2 engine its waves play on, the thread that moves its cues on,
 * and the notices the program asked for. */
#include "xact_private.h"
#include <stddef.h>

#define TICK 10
#define FOUR(a, b, c, d) ((UINT32)(BYTE)(a) | (UINT32)(BYTE)(b) << 8 | (UINT32)(BYTE)(c) << 16 | (UINT32)(BYTE)(d) << 24)
/* A wave of a file this library reads whole is not longer. */
#define MOST_FILE 0x40000000

static xact_engine *engine_of(xact_engine_face *face) { return CONTAINING_RECORD(face, xact_engine, face); }

UINT32 now_in_ms(void)
{
	LARGE_INTEGER count, rate;
	QueryPerformanceCounter(&count);
	QueryPerformanceFrequency(&rate);
	return (UINT32)(count.QuadPart / rate.QuadPart * 1000 + count.QuadPart % rate.QuadPart * 1000 / rate.QuadPart);
}

float any_number(xact_engine *engine)
{
	engine->random ^= engine->random << 13;
	engine->random ^= engine->random >> 17;
	engine->random ^= engine->random << 5;
	return (float)(engine->random >> 8) / 0x1000000;
}

/* ---- notices ---- */

static BOOL is_of_wave(BYTE type) { return type >= NOTICE_WAVE_PREPARED && type <= NOTICE_WAVE_DESTROYED; }
/* What the thread of the engine tells: how far what plays has come. The rest the program hears from its own calls. */
static BOOL is_progress(BYTE type)
{
	return type == NOTICE_WAVE_PLAY || type == NOTICE_WAVE_STOP || type == NOTICE_WAVE_LOOPED || type == NOTICE_CUE_STOP || type == NOTICE_MARKER;
}

/* What a notice is about, by the members its type has. */
static xact_wanted_notice about(const xact_notice *notice)
{
	xact_wanted_notice of = {.type = notice->type, .cue_index = XACT_NONE, .wave_index = XACT_NONE};
	if (is_of_wave(notice->type)) {
		of.wave_bank = notice->wave.bank;
		of.wave_index = notice->wave.index;
		of.sound_bank = notice->wave.sound_bank;
		of.cue_index = notice->wave.cue_index;
		of.cue = notice->wave.cue;
		of.wave = notice->wave.wave;
	} else if (notice->type == NOTICE_LOCAL_VARIABLE) {
		of.sound_bank = notice->variable.bank;
		of.cue_index = notice->variable.cue_index;
		of.cue = notice->variable.cue;
	} else if (notice->type <= NOTICE_MARKER) {
		of.sound_bank = notice->cue.bank;
		of.cue_index = notice->cue.index;
		of.cue = notice->cue.cue;
	} else if (notice->type == NOTICE_SOUND_BANK_DESTROYED)
		of.sound_bank = notice->sound_bank;
	else if (notice->type != NOTICE_GLOBAL_VARIABLE)
		of.wave_bank = notice->wave_bank;
	return of;
}

/* A filter that has nothing to do with the type of the notice does not count, nor does the place of a cue or a wave in no bank. */
static BOOL fits(const xact_wanted_notice *wanted, const xact_wanted_notice *of)
{
	const BYTE type = of->type;
	const BOOL cue = type <= NOTICE_MARKER || type == NOTICE_LOCAL_VARIABLE || is_of_wave(type), wave = is_of_wave(type);
	const BOOL sounds = cue || type == NOTICE_SOUND_BANK_DESTROYED, waves = !sounds && type != NOTICE_GLOBAL_VARIABLE;
	if (wanted->type != type || (sounds && wanted->sound_bank && wanted->sound_bank != of->sound_bank) || ((wave || waves) && wanted->wave_bank && wanted->wave_bank != of->wave_bank))
		return FALSE;
	if (cue && ((wanted->cue && wanted->cue != of->cue) || (wanted->sound_bank && wanted->cue_index != XACT_NONE && wanted->cue_index != of->cue_index)))
		return FALSE;
	return !wave || !((wanted->wave && wanted->wave != of->wave) || (wanted->wave_bank && wanted->wave_index != XACT_NONE && wanted->wave_index != of->wave_index));
}

/* A notice goes to the last that asked for it, and who asked for but one is then forgotten. */
static void deliver(xact_engine *engine, xact_notice *notice)
{
	const xact_wanted_notice of = about(notice);
	for (wanted_notice **at = &engine->wanted; *at; at = &(*at)->next) {
		wanted_notice *const found = *at;
		if (!fits(&found->wanted, &of))
			continue;
		notice->context = found->wanted.context;
		notice->time = now_in_ms() & MAXLONG;
		if (!(found->wanted.flags & NOTICE_PERSISTS)) {
			*at = found->next;
			HeapFree(GetProcessHeap(), 0, found);
		}
		engine->callback(notice);
		return;
	}
}

static void deliver_pending(xact_engine *engine, const xact_wanted_notice *only)
{
	pending_notice **at = &engine->pending;
	while (*at) {
		pending_notice *const next = *at;
		if (only) {
			const xact_wanted_notice of = about(&next->notice);
			if (!(only->cue ? of.cue == only->cue : only->wave ? of.wave == only->wave : only->sound_bank ? of.sound_bank == only->sound_bank : of.wave_bank == only->wave_bank)) {
				at = &next->next;
				continue;
			}
		}
		*at = next->next;
		if (engine->last_pending == &next->next)
			engine->last_pending = at;
		deliver(engine, &next->notice);
		HeapFree(GetProcessHeap(), 0, next);
		/* The program may have had the engine do more in the meantime. */
		at = &engine->pending;
	}
}

void tell_later(xact_engine *engine, const xact_notice *notice)
{
	pending_notice *const made = engine->callback ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made) : NULL;
	if (!made)
		return;
	made->notice = *notice;
	*engine->last_pending = made;
	engine->last_pending = &made->next;
}

/* The program hears at once, on its own thread, of what it did itself; whatever is yet to be told about that comes first, while it is still there. */
void tell(xact_engine *engine, xact_notice *notice)
{
	if (!engine->callback)
		return;
	if (engine->moving) {
		tell_later(engine, notice);
		return;
	}
	const xact_wanted_notice of = about(notice);
	deliver_pending(engine, &of);
	deliver(engine, notice);
}

void tell_cue(xact_cue *cue, BYTE type, DWORD marker)
{
	xact_notice made = {.type = type, .cue = {cue->index, &cue->bank->face, &cue->face, marker}};
	if (is_progress(type))
		tell_later(cue->bank->engine, &made);
	else
		tell(cue->bank->engine, &made);
}

void tell_wave(xact_wave *wave, BYTE type)
{
	xact_notice made = {.type = type, .wave = {wave->bank ? &wave->bank->face : NULL, wave->index, XACT_NONE, NULL, NULL, &wave->face}};
	if (wave->cue) {
		made.wave.cue_index = wave->cue->index;
		made.wave.sound_bank = &wave->cue->bank->face;
		made.wave.cue = &wave->cue->face;
	}
	if (is_progress(type))
		tell_later(wave->engine, &made);
	else
		tell(wave->engine, &made);
}

/* ---- the reverb ---- */

/* The parameters of a preset in their order in the file. */
enum { REFLECTIONS_DELAY, REVERB_DELAY, POSITION_LEFT, POSITION_RIGHT, MATRIX_LEFT, MATRIX_RIGHT, EARLY_DIFFUSION, LATE_DIFFUSION, LOW_GAIN, LOW_CUTOFF, HIGH_GAIN, HIGH_CUTOFF, REAR_DELAY, ROOM_FREQUENCY,
	ROOM_MAIN, ROOM_HF, REFLECTIONS_GAIN, REVERB_GAIN, DECAY_TIME, DENSITY, ROOM_SIZE, WET_DRY_MIX, REVERB_PARAMETERS };

static void set_reverb(xact_engine *engine)
{
	const settings *const project = &engine->settings;
	float value[REVERB_PARAMETERS];
	if (!engine->reverb || project->presets[0].count < REVERB_PARAMETERS)
		return;
	const effect_parameter *const from = project->presets[0].parameters;
	for (UINT32 at = 0; at < REVERB_PARAMETERS; ++at)
		value[at] = from[at].value;
	for (UINT32 at = 0; at < project->curve_count; ++at) {
		const curve *const its = project->curves + at;
		const UINT32 parameter = its->parameter - CURVE_EFFECT;
		if (its->parameter >= CURVE_EFFECT && parameter < REVERB_PARAMETERS && !(project->variables[its->variable].flags & VARIABLE_OF_CUE))
			value[parameter] = max(from[parameter].low, min(from[parameter].high, curve_at(its, project->variables[its->variable].value)));
	}
	if (!memcmp(value, engine->reverb_values, sizeof value))
		return;
	memcpy(engine->reverb_values, value, sizeof value);
	const reverb_parameters set = {.wet_dry_mix = value[WET_DRY_MIX], .reflections_delay = (UINT32)value[REFLECTIONS_DELAY], .reverb_delay = (BYTE)value[REVERB_DELAY], .rear_delay = (BYTE)value[REAR_DELAY],
		.side_delay = (BYTE)value[REAR_DELAY], .position_left = (BYTE)value[POSITION_LEFT], .position_right = (BYTE)value[POSITION_RIGHT], .matrix_left = (BYTE)value[MATRIX_LEFT],
		.matrix_right = (BYTE)value[MATRIX_RIGHT], .early_diffusion = (BYTE)value[EARLY_DIFFUSION], .late_diffusion = (BYTE)value[LATE_DIFFUSION], .low_eq_gain = (BYTE)value[LOW_GAIN],
		.low_eq_cutoff = (BYTE)value[LOW_CUTOFF], .high_eq_gain = (BYTE)value[HIGH_GAIN], .high_eq_cutoff = (BYTE)value[HIGH_CUTOFF], .room_filter_frequency = value[ROOM_FREQUENCY],
		.room_filter_main = value[ROOM_MAIN], .room_filter_hf = value[ROOM_HF], .reflections_gain = value[REFLECTIONS_GAIN], .reverb_gain = value[REVERB_GAIN], .decay_time = value[DECAY_TIME],
		.density = value[DENSITY], .room_size = value[ROOM_SIZE]};
	effect_set_parameters((IXAudio2Voice *)engine->reverb, 0, &set, sizeof set, XAUDIO2_COMMIT_NOW);
}

/* One channel in, and out what the reverb makes of the speakers there are. */
static HRESULT make_reverb(xact_engine *engine)
{
	IUnknown *effect;
	HRESULT status = CreateAudioReverb(&effect);
	if (FAILED(status))
		return status;
	XAUDIO2_EFFECT_DESCRIPTOR descriptor = {effect, TRUE, engine->mastering->channels == 6 ? 6 : 1};
	const XAUDIO2_EFFECT_CHAIN chain = {1, &descriptor};
	XAUDIO2_SEND_DESCRIPTOR to = {0, &engine->mastering->iface.voice};
	const XAUDIO2_VOICE_SENDS sends = {1, &to};
	status = IXAudio2_CreateSubmixVoice(&engine->audio->IXAudio2_iface, &engine->reverb, 1, engine->mastering->rate, 0, 0, &sends, &chain);
	IUnknown_Release(effect);
	return status;
}

/* ---- the clock ---- */

/* What has ended goes only when the program has the engine do its work. */
static void move_all(xact_engine *engine, BOOL clean)
{
	engine->moving = TRUE;
	set_reverb(engine);
	for (xact_sound_bank *bank = engine->sound_banks; bank; bank = bank->next)
		for (xact_cue *each = bank->playing, *next; each; each = next) {
			move_cue(each);
			next = each->next;
			if (clean && each->unowned && each->state & XACT_STOPPED)
				destroy_cue(each);
			else if (clean)
				clean_cue(each);
		}
	for (xact_wave *each = engine->waves, *next; each; each = next) {
		next = each->next;
		if (each->cue)
			continue;
		move_wave(each);
		if (clean && each->unowned && each->state & XACT_STOPPED)
			destroy_wave(each);
	}
	engine->moving = FALSE;
	deliver_pending(engine, NULL);
}

/* It leaves out a turn rather than wait for a program that is inside the engine, which may be ending this very thread. */
static DWORD WINAPI keep_moving(void *context)
{
	xact_engine *const engine = context;
	while (WaitForSingleObject(engine->quit, TICK) == WAIT_TIMEOUT)
		if (TryEnterCriticalSection(&engine->lock)) {
			move_all(engine, FALSE);
			LeaveCriticalSection(&engine->lock);
		}
	return 0;
}

/* ---- beginning and ending ---- */

static HRESULT open_audio(xact_engine *self, void *given, void *mastering, const WCHAR *device)
{
	IXAudio2MasteringVoice *made;
	HRESULT status = S_OK;
	if (given) {
		if (!(self->audio = engine_given(given)))
			return E_INVALIDARG;
		IXAudio2_AddRef(&self->audio->IXAudio2_iface);
	} else {
		IXAudio2 *audio;
		if (FAILED(status = XAudio2Create(&audio, 0, XAUDIO2_DEFAULT_PROCESSOR)))
			return status;
		self->audio = engine_from(audio);
	}
	if (given && mastering) {
		self->mastering = voice_from(mastering);
		return self->mastering->engine == self->audio && self->mastering->kind == MASTERING_VOICE ? S_OK : E_INVALIDARG;
	}
	status = IXAudio2_CreateMasteringVoice(&self->audio->IXAudio2_iface, &made, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0, device && *device ? device : NULL, NULL, AudioCategory_GameEffects);
	if (SUCCEEDED(status)) {
		self->mastering = voice_from(made);
		self->own_mastering = TRUE;
	}
	return status;
}

static void clean(xact_engine *self)
{
	while (self->pending) {
		pending_notice *const gone = self->pending;
		self->pending = gone->next;
		HeapFree(GetProcessHeap(), 0, gone);
	}
	self->last_pending = &self->pending;
	while (self->wanted) {
		wanted_notice *const gone = self->wanted;
		self->wanted = gone->next;
		HeapFree(GetProcessHeap(), 0, gone);
	}
	if (self->reverb)
		IXAudio2SubmixVoice_DestroyVoice(self->reverb);
	if (self->own_mastering)
		source_voice_vtbl.DestroyVoice((IXAudio2SourceVoice *)&self->mastering->iface.voice);
	if (self->audio)
		IXAudio2_Release(&self->audio->IXAudio2_iface);
	arena_free(&self->settings.memory);
	CoTaskMemFree(self->managed);
	memset(&self->settings, 0, sizeof self->settings);
	memset(self->reverb_values, 0, sizeof self->reverb_values);
	self->managed = NULL;
	self->callback = NULL;
	self->reverb = NULL;
	self->mastering = NULL;
	self->audio = NULL;
	self->own_mastering = FALSE;
	self->running = FALSE;
}

static HRESULT WINAPI engine_initialize(xact_engine_face *face, const xact_parameters *given)
{
	xact_engine *const self = engine_of(face);
	if (!given)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	HRESULT status = self->running ? XACT_ALREADY_INITIALIZED : S_OK;
	if (SUCCEEDED(status)) {
		status = given->settings ? read_settings(&self->settings, given->settings, given->settings_size) : S_OK;
		if (SUCCEEDED(status))
			/* The last two members came with the third version. */
			status = self->is_second ? open_audio(self, NULL, NULL, given->renderer) : open_audio(self, given->audio, given->mastering, given->renderer);
		if (SUCCEEDED(status) && self->settings.preset_count)
			status = make_reverb(self);
		if (SUCCEEDED(status)) {
			self->read_file = given->read_file ? given->read_file : (xact_read_file)ReadFile;
			self->read_result = given->read_result ? given->read_result : GetOverlappedResult;
			self->callback = given->callback;
			self->quit = CreateEventW(NULL, TRUE, FALSE, NULL);
			self->thread = self->quit ? CreateThread(NULL, 0, keep_moving, self, 0, NULL) : NULL;
			if (!self->thread)
				status = E_OUTOFMEMORY;
		}
		if (SUCCEEDED(status)) {
			self->managed = given->settings_flags & XACT_MANAGE_DATA ? given->settings : NULL;
			self->running = TRUE;
		} else {
			if (self->quit)
				CloseHandle(self->quit);
			self->quit = NULL;
			clean(self);
		}
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI engine_shut_down(xact_engine_face *face)
{
	xact_engine *const self = engine_of(face);
	if (!self->running)
		return XACT_NOT_INITIALIZED;
	SetEvent(self->quit);
	WaitForSingleObject(self->thread, INFINITE);
	EnterCriticalSection(&self->lock);
	CloseHandle(self->thread);
	CloseHandle(self->quit);
	self->thread = self->quit = NULL;
	deliver_pending(self, NULL);
	while (self->sound_banks)
		destroy_sound_bank(self->sound_banks);
	while (self->wave_banks)
		destroy_wave_bank(self->wave_banks);
	while (self->waves)
		destroy_wave(self->waves);
	clean(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT WINAPI engine_do_work(xact_engine_face *face)
{
	xact_engine *const self = engine_of(face);
	if (!self->running)
		return XACT_NOT_INITIALIZED;
	EnterCriticalSection(&self->lock);
	move_all(self, TRUE);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

/* ---- the devices ---- */

static HRESULT WINAPI engine_renderer_count(xact_engine_face *face, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = default_output(NULL, NULL, NULL);
	return S_OK;
}

static HRESULT WINAPI engine_renderer_details(xact_engine_face *face, WORD index, xact_renderer *out)
{
	if (!out)
		return E_INVALIDARG;
	memset(out, 0, sizeof *out);
	WCHAR id[OUTPUT_TEXT], name[OUTPUT_TEXT];
	if (index || !default_output(id, name, NULL))
		return XAUDIO2_E_INVALID_CALL;
	lstrcpynW(out->id, id, XACT_NAME);
	lstrcpynW(out->name, name, XACT_NAME);
	out->is_default = TRUE;
	return S_OK;
}

static HRESULT WINAPI engine_mix_format(xact_engine_face *face, WAVEFORMATEXTENSIBLE *out)
{
	const xact_engine *const self = engine_of(face);
	if (!out)
		return E_INVALIDARG;
	if (!self->running)
		return XACT_NOT_INITIALIZED;
	memset(out, 0, sizeof *out);
	return default_output(NULL, NULL, out) ? S_OK : E_FAIL;
}

/* ---- banks and waves ---- */

#define BEGIN xact_engine *const self = engine_of(face); if (!self->running) return XACT_NOT_INITIALIZED; EnterCriticalSection(&self->lock)
#define END LeaveCriticalSection(&self->lock)

static HRESULT WINAPI engine_sound_bank(xact_engine_face *face, const void *data, DWORD size, DWORD flags, DWORD attributes, xact_sound_bank_face **out)
{
	if (!data || !out)
		return E_INVALIDARG;
	*out = NULL;
	BEGIN;
	const HRESULT status = make_sound_bank(self, data, size, flags, out);
	END;
	return status;
}

static HRESULT WINAPI engine_memory_bank(xact_engine_face *face, const void *data, DWORD size, DWORD flags, DWORD attributes, xact_wave_bank_face **out)
{
	if (!data || !out)
		return E_INVALIDARG;
	*out = NULL;
	BEGIN;
	const HRESULT status = make_memory_bank(self, data, size, flags, out);
	END;
	return status;
}

static HRESULT WINAPI engine_streaming_bank(xact_engine_face *face, const xact_streaming *from, xact_wave_bank_face **out)
{
	if (!from || !out)
		return E_INVALIDARG;
	*out = NULL;
	BEGIN;
	const HRESULT status = make_streaming_bank(self, from, out);
	END;
	return status;
}

static HRESULT make_loose_wave(xact_engine *self, const wave_source *source, DWORD flags, DWORD offset, BYTE loops, void *managed, xact_wave_face **out)
{
	xact_wave *made;
	EnterCriticalSection(&self->lock);
	const HRESULT status = make_wave(self, source, NULL, XACT_NONE, flags, offset, loops, FALSE, FALSE, &made);
	if (SUCCEEDED(status)) {
		made->managed = managed;
		*out = &made->face;
		if (made->state & XACT_PREPARED)
			tell_wave(made, NOTICE_WAVE_PREPARED);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* The numbers a bank keeps for the block and the rate of a wave of WMA. */
static BOOL packed_format(const WAVEFORMATEX *from, xact_wave_format *out)
{
	switch (from->wFormatTag) {
	case WAVE_FORMAT_PCM:
		*out = MAKE_FORMAT(WAVE_PCM, from->nChannels, from->nSamplesPerSec, from->nBlockAlign, from->wBitsPerSample == 16);
		return from->wBitsPerSample == 8 || from->wBitsPerSample == 16;
	case WAVE_FORMAT_ADPCM:
		*out = MAKE_FORMAT(WAVE_ADPCM, from->nChannels, from->nSamplesPerSec, from->nBlockAlign / max(from->nChannels, 1) - 22, 0);
		return TRUE;
	case WAVE_FORMAT_WMAUDIO2:
	case WAVE_FORMAT_WMAUDIO3: {
		const UINT32 block = wma_block_code(from->nBlockAlign, from->nAvgBytesPerSec);
		*out = MAKE_FORMAT(WAVE_WMA, from->nChannels, from->nSamplesPerSec, block, from->wFormatTag == WAVE_FORMAT_WMAUDIO3);
		return block != XACT_NONE;
	}
	default:
		return FALSE;
	}
}

/* A RIFF file of samples, or of packets of WMA with the bytes decoded after each. */
static HRESULT read_wave_file(BYTE *data, UINT32 size, wave_source *out)
{
	reader from = {data, data, data + size, FALSE};
	const UINT32 riff = take(&from, 4);
	WAVEFORMATEX format = {0};
	skip(&from, 4);
	const UINT32 kind = take(&from, 4);
	if (from.bad || riff != FOUR('R', 'I', 'F', 'F') || (kind != FOUR('W', 'A', 'V', 'E') && kind != FOUR('X', 'W', 'M', 'A')))
		return XACT_INVALID_DATA;
	memset(out, 0, sizeof *out);
	while (from.end - from.at >= 8) {
		const UINT32 name = take(&from, 4), length = min(take(&from, 4), (UINT32)(from.end - from.at));
		if (name == FOUR('f', 'm', 't', ' '))
			memcpy(&format, from.at, min(length, sizeof format));
		else if (name == FOUR('d', 'a', 't', 'a')) {
			out->data = from.at;
			out->entry.play.length = length;
		} else if (name == FOUR('d', 'p', 'd', 's')) {
			out->seek_table = (const UINT32 *)from.at;
			out->seek_count = length / 4;
		}
		skip(&from, min(length + (length & 1), (UINT32)(from.end - from.at)));
	}
	return out->data && packed_format(&format, &out->entry.format) ? S_OK : XACT_INVALID_DATA;
}

static HRESULT WINAPI engine_wave_of_file(xact_engine_face *face, DWORD flags, const char *path, WORD packet, DWORD alignment, DWORD offset, BYTE loops, xact_wave_face **out)
{
	xact_engine *const self = engine_of(face);
	wave_source source;
	LARGE_INTEGER size;
	DWORD done;
	if (!path || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (!self->running)
		return XACT_NOT_INITIALIZED;
	const HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	BYTE *const data = GetFileSizeEx(file, &size) && size.QuadPart < MOST_FILE ? HeapAlloc(GetProcessHeap(), 0, size.LowPart) : NULL;
	HRESULT status = !data ? E_OUTOFMEMORY : ReadFile(file, data, size.LowPart, &done, NULL) && done == size.LowPart ? S_OK : XACT_READ_FAILED;
	CloseHandle(file);
	if (SUCCEEDED(status))
		status = read_wave_file(data, size.LowPart, &source);
	if (SUCCEEDED(status))
		status = make_loose_wave(self, &source, flags, offset, loops, data, out);
	if (FAILED(status))
		HeapFree(GetProcessHeap(), 0, data);
	return status;
}

/* A wave of WMA comes with the bytes decoded after each of its packets, as many as those are. */
static HRESULT WINAPI engine_wave_of_memory(xact_engine_face *face, DWORD flags, xact_entry entry, DWORD *seek_table, BYTE *data, DWORD offset, BYTE loops, xact_wave_face **out)
{
	xact_engine *const self = engine_of(face);
	if (!data || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (!self->running)
		return XACT_NOT_INITIALIZED;
	const wave_source source = {.entry = entry, .data = data + entry.play.offset, .seek_table = (const UINT32 *)seek_table, .seek_count = seek_table ? wma_packets(&entry) : 0};
	return make_loose_wave(self, &source, flags, offset, loops, NULL, out);
}

static HRESULT WINAPI engine_wave_of_stream(xact_engine_face *face, DWORD flags, xact_entry entry, xact_streaming from, DWORD alignment, DWORD *seek_table, DWORD offset, BYTE loops, xact_wave_face **out)
{
	xact_engine *const self = engine_of(face);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!self->running)
		return XACT_NOT_INITIALIZED;
	const wave_source source = {.entry = entry, .file = from.file, .file_offset = from.offset + entry.play.offset, .seek_table = (const UINT32 *)seek_table, .seek_count = seek_table ? wma_packets(&entry) : 0};
	return make_loose_wave(self, &source, flags, offset, loops, NULL, out);
}

/* ---- what the program asks to be told ---- */

static BOOL is_wanted(const wanted_notice *of, const xact_wanted_notice *given)
{
	const xact_wanted_notice *const own = &of->wanted;
	return own->type == given->type && own->flags == given->flags && own->sound_bank == given->sound_bank && own->wave_bank == given->wave_bank && own->cue == given->cue && own->wave == given->wave &&
		own->cue_index == given->cue_index && own->wave_index == given->wave_index && own->context == given->context;
}

static void forget_wanted(xact_engine *self, const xact_wanted_notice *given)
{
	for (wanted_notice **at = &self->wanted; *at;) {
		wanted_notice *const gone = *at;
		if (given && !is_wanted(gone, given)) {
			at = &gone->next;
			continue;
		}
		*at = gone->next;
		HeapFree(GetProcessHeap(), 0, gone);
	}
}

static HRESULT WINAPI engine_want_notice(xact_engine_face *face, const xact_wanted_notice *given)
{
	if (!given)
		return E_INVALIDARG;
	BEGIN;
	HRESULT status = !self->callback ? XACT_NO_CALLBACK : !given->type || given->type > NOTICE_WAVE_BANK_INVALID ? E_INVALIDARG : S_OK;
	wanted_notice *const made = SUCCEEDED(status) ? HeapAlloc(GetProcessHeap(), 0, sizeof *made) : NULL;
	if (made) {
		forget_wanted(self, given);
		made->wanted = *given;
		made->next = self->wanted;
		self->wanted = made;
	} else if (SUCCEEDED(status))
		status = E_OUTOFMEMORY;
	END;
	return status;
}

/* Nothing given is everything asked for. */
static HRESULT WINAPI engine_unwant_notice(xact_engine_face *face, const xact_wanted_notice *given)
{
	BEGIN;
	const HRESULT status = self->callback ? S_OK : XACT_NO_CALLBACK;
	if (SUCCEEDED(status))
		forget_wanted(self, given);
	END;
	return status;
}

/* ---- categories and variables ---- */

static WORD WINAPI engine_category(xact_engine_face *face, const char *name)
{
	const settings *const project = &engine_of(face)->settings;
	for (UINT32 at = 0; name && at < project->category_count; ++at)
		if (!strcmp(project->categories[at].name, name))
			return (WORD)at;
	return XACT_NONE;
}

/* The first engine took any category when it had no settings. */
static HRESULT check_category(const xact_engine *self, UINT32 index)
{
	if (!self->settings.category_count)
		return self->is_oldest ? S_OK : XACT_NO_SETTINGS;
	return index < self->settings.category_count ? S_OK : XACT_INVALID_CATEGORY;
}

static HRESULT WINAPI engine_stop(xact_engine_face *face, WORD index, DWORD flags)
{
	BEGIN;
	const HRESULT status = check_category(self, index);
	for (xact_sound_bank *bank = SUCCEEDED(status) ? self->sound_banks : NULL; bank; bank = bank->next)
		for (xact_cue *each = bank->playing; each; each = each->next)
			if (each->sound && category_within(&self->settings, each->sound->of->category, index))
				stop_cue(each, flags & XACT_STOP_IMMEDIATE);
	END;
	return status;
}

static HRESULT WINAPI engine_pause(xact_engine_face *face, WORD index, BOOL pause)
{
	BEGIN;
	const HRESULT status = check_category(self, index);
	for (xact_sound_bank *bank = SUCCEEDED(status) ? self->sound_banks : NULL; bank; bank = bank->next)
		for (xact_cue *each = bank->playing; each; each = each->next)
			if (each->sound && category_within(&self->settings, each->sound->of->category, index))
				pause_cue(each, pause);
	END;
	return status;
}

static HRESULT WINAPI engine_set_volume(xact_engine_face *face, WORD index, float volume)
{
	if (!(volume >= 0) && engine_of(face)->running && SUCCEEDED(check_category(engine_of(face), index)))
		return E_INVALIDARG;
	BEGIN;
	const HRESULT status = check_category(self, index);
	if (SUCCEEDED(status) && index < self->settings.category_count)
		self->settings.categories[index].wanted = min(XAUDIO2_MAX_VOLUME_LEVEL, volume);
	END;
	return status;
}

static BOOL has_variable(const xact_engine *self, UINT32 index, BOOL writes)
{
	const UINT32 flags = index < self->settings.variable_count ? self->settings.variables[index].flags : 0;
	return flags & VARIABLE_PUBLIC && !(flags & VARIABLE_OF_CUE) && !(writes && flags & VARIABLE_READ_ONLY);
}

static WORD WINAPI engine_variable_index(xact_engine_face *face, const char *name)
{
	const xact_engine *const self = engine_of(face);
	for (UINT32 at = 0; name && at < self->settings.variable_count; ++at)
		if (has_variable(self, at, FALSE) && !strcmp(self->settings.variables[at].name, name))
			return (WORD)at;
	return XACT_NONE;
}

/* The variables of an engine that has not begun are those of one without settings. */
static HRESULT WINAPI engine_set_variable(xact_engine_face *face, WORD index, float value)
{
	xact_engine *const self = engine_of(face);
	EnterCriticalSection(&self->lock);
	const BOOL right = has_variable(self, index, TRUE);
	if (right) {
		variable *const of = self->settings.variables + index;
		of->value = max(of->low, min(of->high, value));
		tell(self, &(xact_notice){.type = NOTICE_GLOBAL_VARIABLE, .variable = {XACT_NONE, NULL, NULL, index, of->value, FALSE}});
	}
	END;
	return right ? S_OK : XACT_INVALID_VARIABLE;
}
