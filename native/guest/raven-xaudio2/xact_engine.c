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

static HRESULT WINAPI engine_get_variable(xact_engine_face *face, WORD index, float *out)
{
	if (!out)
		return E_INVALIDARG;
	xact_engine *const self = engine_of(face);
	EnterCriticalSection(&self->lock);
	const HRESULT status = !self->settings.variable_count ? XACT_NO_SETTINGS : has_variable(self, index, FALSE) ? S_OK : XACT_INVALID_VARIABLE;
	if (SUCCEEDED(status))
		*out = self->settings.variables[index].value;
	END;
	return status;
}

/* ---- the object and its classes ---- */

/* Each of the second version has an interface of its own; the third had three. */
enum { SECOND_VERSIONS = 11, FIRST_WITH_WAVES = 5, FIRST_WITH_FORMAT = 7, THIRD_INTERFACES = 3 };
#define G(a, b, c, d, e, f, g, h, i, j, k) {0x##a, 0x##b, 0x##c, {0x##d, 0x##e, 0x##f, 0x##g, 0x##h, 0x##i, 0x##j, 0x##k}}
static const GUID third_interfaces[THIRD_INTERFACES] = {G(9e33f661, 2d07, 43ec, 97, 04, bb, cb, 71, a5, 49, 72), G(e72c1b9a, d717, 41c0, 81, a6, 50, eb, 56, e8, 06, 49),
	G(b1ee676a, d9cd, 4d2a, 89, a8, fa, 53, eb, 9e, 48, 0b)};
/* The interface, the engine, the one that a sound designer can listen in on, and the one that checks its caller. */
static const GUID second_classes[SECOND_VERSIONS][4] = {
	{G(0aa000a0, f404, 11d9, bd, 7a, 00, 10, dc, 4f, 8f, 81), G(0aa000aa, f404, 11d9, bd, 7a, 00, 10, dc, 4f, 8f, 81), G(0aa000ab, f404, 11d9, bd, 7a, 00, 10, dc, 4f, 8f, 81),
		G(0aa000ac, f404, 11d9, bd, 7a, 00, 10, dc, 4f, 8f, 81)},
	{G(7cdd1894, 643b, 4168, 83, 6f, d1, 9d, 59, d0, ce, 53), G(1f1b577e, 5e5a, 4e8a, ba, 73, c6, 57, ea, 8e, 85, 98), G(fcecc8be, b09a, 48cb, 92, 08, 95, a7, ed, 45, 82, a6),
		G(2b4a46bb, ae7a, 4072, ae, 18, 11, 28, 15, 4f, ba, 97)},
	{G(9c454686, b827, 4e5e, 88, d9, 5b, 99, d6, 6b, 02, 2f), G(c60fae90, 4183, 4a3f, b2, f7, ac, 1d, c4, 9b, 0e, 5c), G(4cb2112c, 62e9, 43fc, 8d, 9d, 6c, a0, 8c, ed, 45, f1),
		G(3ec76fdc, b626, 43fb, be, 22, 9b, 43, 1d, 06, b9, 68)},
	{G(b28629f1, 0cb0, 47bc, b4, 6a, a2, a1, a7, 29, 6f, 02), G(1138472b, d187, 44e9, 81, f2, ae, 1b, 0e, 77, 85, f1), G(07fb2b69, 0ee4, 4eee, bb, e8, c7, 62, 89, 79, 87, 17),
		G(9ebf716a, 4c83, 4db0, 9a, 5a, c7, 27, de, 92, b2, 73)},
	{G(43a0d4a8, 9387, 4e06, 94, 33, 65, 41, 8f, e7, 0a, 67), G(bc3e0fc6, 2e0d, 4c45, bc, 61, d9, c3, 28, 31, 9b, d8), G(30bad9f7, 0018, 49e9, bf, 94, 4a, e8, 9c, c5, 4d, 64),
		G(74ee14d5, ca1d, 44ac, 8b, d3, fa, 94, f7, 34, 6e, 24)},
	{G(f9df94ad, 6960, 4307, bf, ad, 4e, 97, ac, 18, 94, c6), G(54b68bc7, 3a45, 416b, a8, c9, 19, bf, 19, ec, 1d, f5), G(aeaf4809, 6e94, 4663, 8f, f8, 1b, 4c, 7c, 0e, 6d, fd),
		G(290d0a8c, a131, 4cf4, 8b, bd, 37, d0, 2b, 59, cc, 4a)},
	{G(5a5d41d0, 2161, 4a39, aa, dc, 11, 49, 30, 14, 7e, aa), G(3a2495ce, 31d0, 435b, 8c, cf, e9, f0, 84, 3f, d9, 60), G(a17e147b, c168, 45d4, 95, f6, b2, 15, 15, ec, 1e, 66),
		G(fe7e064f, f9ea, 49ee, ba, 64, 84, 5e, 42, 35, 59, c5)},
	{G(c2f0af68, 1f6d, 40ed, 96, 4f, 26, 25, 68, 42, ed, c4), G(cd0d66ec, 8057, 43f5, ac, bd, 66, df, b3, 6f, d7, 8c), G(9b94bf7a, ce0f, 4c68, 8b, 5e, d0, 62, cb, 37, 30, c3),
		G(1bd54a4b, a1dc, 4e4c, 92, a2, 73, ed, 33, 55, 21, 48)},
	{G(f1fff4f0, ec75, 45cb, 98, 6d, e6, 37, f7, e7, cd, d5), G(77c56bf4, 18a1, 42b0, 88, af, 50, 72, ce, 81, 49, 49), G(46f7c2b1, 774b, 419e, 9a, be, a4, 8f, b0, 42, a3, b0),
		G(307473ef, c3d4, 4d97, 9b, 9c, ce, 23, 92, 85, 21, db)},
	{G(893ff2e4, 8d03, 4d5f, b0, aa, 36, 3a, 9c, bb, f4, 37), G(343e68e6, 8f82, 4a8d, a2, da, 6e, 9a, 94, 4b, 37, 8c), G(cedde475, 50b5, 47ef, 91, a7, 3b, 49, a0, e8, e5, 88),
		G(3cbb606b, 06f1, 473e, 9d, d5, 0e, 4a, 3b, 47, 14, 13)},
	{G(5ac3994b, ac77, 4c40, b9, fd, 7d, 5a, fb, e9, 64, c5), G(65d822a4, 4799, 42c6, 9b, 18, d2, 6c, f6, 6d, d3, 20), G(03dd980d, eca1, 4de0, 98, 22, eb, 22, 44, a0, e2, 75),
		G(871dc2b3, c947, 4aed, bf, ad, a1, 79, 18, fb, cf, 05)},
};
/* The engines of 3.0 to 3.7, and those two others, which every one of them shares and which make whichever interface is asked for. */
static const struct third_class {
	GUID clsid;
	int which;
} third_classes[] = {
	{G(3b80ee2a, b0f5, 4780, 9e, 30, 90, cb, 39, 68, 5b, 03), 0}, {G(962f5027, 99be, 4692, a4, 68, 85, 80, 2c, f8, de, 61), 1}, {G(d3332f02, 3dd0, 4de9, 9a, ec, 20, d8, 5c, 41, 11, b6), 1},
	{G(94c1affa, 66e7, 4961, 95, 21, cf, de, f3, 12, 8d, 4f), 1}, {G(0977d092, 2d95, 4e43, 8d, 42, 9d, dc, c2, 54, 5e, d5), 1}, {G(074b110f, 7f58, 4743, ae, a5, 12, f1, 5b, 50, 74, ed), 2},
	{G(248d8a3b, 6256, 44d3, a0, 18, 2a, c9, 6c, 45, 9f, 47), 2}, {G(bcc782bc, 6492, 4c22, 8c, 35, f5, d7, 2f, e7, 3c, 6e), 2}, {G(9ecdd80d, 0e81, 40d8, 89, 03, 2b, f7, b1, 31, ac, 43), -1},
	{G(02860630, bf3b, 42a8, b1, 4e, 91, ed, a2, f5, 1e, a5), -1},
};

static HRESULT WINAPI engine_query_face(xact_engine_face *face, REFIID iid, void **out)
{
	const xact_engine *const self = engine_of(face);
	if (!out)
		return E_POINTER;
	BOOL has = IsEqualGUID(iid, &IID_IUnknown) || (self->iid && IsEqualGUID(iid, self->iid));
	for (int at = 0; at < THIRD_INTERFACES && !self->iid; ++at)
		has |= IsEqualGUID(iid, third_interfaces + at);
	*out = has ? face : NULL;
	if (has)
		face->calls->reference(face);
	return has ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI engine_reference(xact_engine_face *face) { return InterlockedIncrement(&engine_of(face)->held); }

static ULONG WINAPI engine_let_go(xact_engine_face *face)
{
	xact_engine *const self = engine_of(face);
	const ULONG left = InterlockedDecrement(&self->held);
	if (left)
		return left;
	engine_shut_down(face);
	DeleteCriticalSection(&self->lock);
	HeapFree(GetProcessHeap(), 0, self);
	return 0;
}

static const struct xact_engine_face_calls engine_calls = {engine_query_face, engine_reference, engine_let_go, engine_renderer_count, engine_renderer_details, engine_mix_format, engine_initialize,
	engine_shut_down, engine_do_work, engine_sound_bank, engine_memory_bank, engine_streaming_bank, engine_wave_of_file, engine_wave_of_memory, engine_wave_of_stream, engine_want_notice, engine_unwant_notice,
	engine_category, engine_stop, engine_set_volume, engine_pause, engine_variable_index, engine_set_variable, engine_get_variable};
static const void *const first_engine_calls[] = {engine_query_face, engine_reference, engine_let_go, engine_renderer_count, engine_renderer_details, engine_initialize, engine_shut_down, engine_do_work,
	engine_sound_bank, engine_memory_bank, engine_streaming_bank, engine_want_notice, engine_unwant_notice, engine_category, engine_stop, engine_set_volume, engine_pause, engine_variable_index,
	engine_set_variable, engine_get_variable};

/* 2.5 and 2.6 had the calls for loose waves, but not yet the one for the format. */
static const void *const middle_engine_calls[] = {engine_query_face, engine_reference, engine_let_go, engine_renderer_count, engine_renderer_details, engine_initialize, engine_shut_down, engine_do_work,
	engine_sound_bank, engine_memory_bank, engine_streaming_bank, engine_wave_of_file, engine_wave_of_memory, engine_wave_of_stream, engine_want_notice, engine_unwant_notice, engine_category, engine_stop,
	engine_set_volume, engine_pause, engine_variable_index, engine_set_variable, engine_get_variable};

typedef struct xact_factory {
	IClassFactory face;
	const GUID *iid;
	BOOL is_oldest, is_first, is_second;
	const void *calls;
} xact_factory;

static HRESULT WINAPI factory_query(IClassFactory *face, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IClassFactory) ? face : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI factory_reference(IClassFactory *face) { return 2; }
static ULONG WINAPI factory_release(IClassFactory *face) { return 1; }

static HRESULT WINAPI factory_create(IClassFactory *face, IUnknown *outer, REFIID iid, void **out)
{
	const xact_factory *const self = CONTAINING_RECORD(face, xact_factory, face);
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	xact_engine *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->face.calls = self->calls;
	made->iid = self->iid;
	made->is_oldest = self->is_oldest;
	made->is_first = self->is_first;
	made->is_second = self->is_second;
	made->held = 1;
	made->last_pending = &made->pending;
	made->random = now_in_ms() | 1;
	InitializeCriticalSection(&made->lock);
	const HRESULT status = engine_query_face(&made->face, iid, out);
	engine_let_go(&made->face);
	return status;
}

static HRESULT WINAPI factory_lock(IClassFactory *face, BOOL lock) { return S_OK; }
static IClassFactoryVtbl factory_calls = {factory_query, factory_reference, factory_release, factory_create, factory_lock};

HRESULT WINAPI raven_xact_class_object(REFCLSID clsid, REFIID iid, void **out)
{
	static xact_factory second[SECOND_VERSIONS], third[ARRAYSIZE(third_classes)];
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	for (UINT32 at = 0; at < ARRAYSIZE(third); ++at)
		if (IsEqualGUID(clsid, &third_classes[at].clsid)) {
			third[at] = (xact_factory){{&factory_calls}, third_classes[at].which < 0 ? NULL : third_interfaces + third_classes[at].which, .calls = &engine_calls};
			return factory_query(&third[at].face, iid, out);
		}
	for (UINT32 at = 0; at < SECOND_VERSIONS; ++at)
		for (UINT32 kind = 1; kind < ARRAYSIZE(second_classes[at]); ++kind)
			if (IsEqualGUID(clsid, second_classes[at] + kind)) {
				second[at] = (xact_factory){{&factory_calls}, second_classes[at], !at, at < FIRST_WITH_WAVES, TRUE,
					at < FIRST_WITH_WAVES ? first_engine_calls : at < FIRST_WITH_FORMAT ? middle_engine_calls : (const void *)&engine_calls};
				return factory_query(&second[at].face, iid, out);
			}
	return CLASS_E_CLASSNOTAVAILABLE;
}
