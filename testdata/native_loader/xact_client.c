/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The sound engines of XACT 2.0 to 3.7: what they answer about a project made here, and what they tell while its cues and waves play. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include "made_sounds.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "xact_answers.inc"
#endif

#define CALL(object, method, ...) (object)->calls->method(object, ##__VA_ARGS__)

DEFINE_GUID(engine_id, 0xbcc782bc, 0x6492, 0x4c22, 0x8c, 0x35, 0xf5, 0xd7, 0x2f, 0xe7, 0x3c, 0x6e);
DEFINE_GUID(engine_face, 0xb1ee676a, 0xd9cd, 0x4d2a, 0x89, 0xa8, 0xfa, 0x53, 0xeb, 0x9e, 0x48, 0x0b);
DEFINE_GUID(old_audio_id, 0x5a508685, 0xa254, 0x4fba, 0x9b, 0x82, 0x9a, 0x24, 0xb0, 0x03, 0x06, 0xaf);
DEFINE_GUID(old_audio_face, 0x8bcf1f58, 0x9fe7, 0x4583, 0x8a, 0xc6, 0xe2, 0xad, 0xc4, 0x65, 0xc8, 0xbb);

static made project, sounds, waves, streamed, spare;

/* ---- the notices, in the order they come ---- */

typedef struct told {
	xact_notice notice;
	DWORD thread;
} told;
static told heard[256];
static int heard_count;

static void WINAPI hear(const xact_notice *notice)
{
	if (heard_count < (int)ARRAYSIZE(heard)) {
		heard[heard_count].notice = *notice;
		heard[heard_count++].thread = GetCurrentThreadId();
	}
}

static const char *const kinds[] = {"?", "cue-ready", "cue-play", "cue-stop", "cue-gone", "mark", "sounds-gone", "waves-gone", "own-value", "value", "?", "?", "wave-ready", "wave-play", "wave-stop",
	"wave-loop", "wave-gone", "waves-ready", "waves-bad"};

static void show_heard(const char *when)
{
	note("%s:", when);
	for (int at = 0; at < heard_count; ++at) {
		const xact_notice *const it = &heard[at].notice;
		note(" %s", kinds[it->type]);
		if (it->type <= NOTICE_MARKER)
			note("(%d,%d%s", it->cue.index, it->type == NOTICE_MARKER ? it->cue.marker : 0, it->cue.cue && it->cue.bank ? ")" : ",none)");
		else if (it->type == NOTICE_LOCAL_VARIABLE || it->type == NOTICE_GLOBAL_VARIABLE)
			note("(%d,%d,%08x,%d)", it->variable.cue_index, it->variable.index, *(UINT32 *)&it->variable.value, it->variable.local);
		else if (it->type >= NOTICE_WAVE_PREPARED && it->type <= NOTICE_WAVE_DESTROYED)
			note("(%d,%d,%d%d%d%d)", it->wave.index, it->wave.cue_index, it->wave.bank != NULL, it->wave.sound_bank != NULL, it->wave.cue != NULL, it->wave.wave != NULL);
		if (it->context)
			note("/%d", (int)(INT_PTR)it->context);
		/* How far a wave or a cue has come may be told by either thread. */
		if (heard[at].thread != GetCurrentThreadId() && it->type != NOTICE_WAVE_PREPARED && it->type != NOTICE_WAVE_PLAY && it->type != NOTICE_WAVE_STOP && it->type != NOTICE_WAVE_LOOPED && it->type != NOTICE_MARKER &&
			it->type != NOTICE_CUE_STOP && it->type != NOTICE_LOCAL_VARIABLE)
			note("!");
	}
	note("\n");
	heard_count = 0;
}

static void work(xact_engine_face *engine, DWORD time)
{
	const DWORD begun = GetTickCount();
	do {
		CALL(engine, do_work);
		Sleep(5);
	} while (GetTickCount() - begun < time);
	CALL(engine, do_work);
}

static DWORD state_of_cue(xact_cue_face *cue)
{
	DWORD state = 0xbad;
	CALL(cue, get_state, &state);
	return state;
}
static DWORD state_of_wave(xact_wave_face *wave)
{
	DWORD state = 0xbad;
	CALL(wave, get_state, &state);
	return state;
}
static DWORD wait_for_cue(xact_engine_face *engine, xact_cue_face *cue, DWORD state)
{
	for (int turn = 0; turn < 600 && !(state_of_cue(cue) & state); ++turn)
		work(engine, 10);
	return state_of_cue(cue);
}
static DWORD wait_for_wave(xact_engine_face *engine, xact_wave_face *wave, DWORD state)
{
	for (int turn = 0; turn < 600 && !(state_of_wave(wave) & state); ++turn)
		work(engine, 10);
	return state_of_wave(wave);
}

/* ---- every version ---- */

static void test_versions(void)
{
	static const WCHAR *const versions[] = {L"{0AA000AA-F404-11D9-BD7A-0010DC4F8F81}{0AA000A0-F404-11D9-BD7A-0010DC4F8F81}", L"{1F1B577E-5E5A-4E8A-BA73-C657EA8E8598}{7CDD1894-643B-4168-836F-D19D59D0CE53}",
		L"{C60FAE90-4183-4A3F-B2F7-AC1DC49B0E5C}{9C454686-B827-4E5E-88D9-5B99D66B022F}", L"{1138472B-D187-44E9-81F2-AE1B0E7785F1}{B28629F1-0CB0-47BC-B46A-A2A1A7296F02}",
		L"{BC3E0FC6-2E0D-4C45-BC61-D9C328319BD8}{43A0D4A8-9387-4E06-9433-65418FE70A67}", L"{54B68BC7-3A45-416B-A8C9-19BF19EC1DF5}{F9DF94AD-6960-4307-BFAD-4E97AC1894C6}",
		L"{3A2495CE-31D0-435B-8CCF-E9F0843FD960}{5A5D41D0-2161-4A39-AADC-114930147EAA}", L"{CD0D66EC-8057-43F5-ACBD-66DFB36FD78C}{C2F0AF68-1F6D-40ED-964F-26256842EDC4}",
		L"{77C56BF4-18A1-42B0-88AF-5072CE814949}{F1FFF4F0-EC75-45CB-986D-E637F7E7CDD5}", L"{343E68E6-8F82-4A8D-A2DA-6E9A944B378C}{893FF2E4-8D03-4D5F-B0AA-363A9CBBF437}",
		L"{65D822A4-4799-42C6-9B18-D26CF66DD320}{5AC3994B-AC77-4C40-B9FD-7D5AFBE964C5}", L"{3B80EE2A-B0F5-4780-9E30-90CB39685B03}{9E33F661-2D07-43EC-9704-BBCB71A54972}",
		L"{962F5027-99BE-4692-A468-85802CF8DE61}{E72C1B9A-D717-41C0-81A6-50EB56E80649}", L"{D3332F02-3DD0-4DE9-9AEC-20D85C4111B6}{E72C1B9A-D717-41C0-81A6-50EB56E80649}",
		L"{94C1AFFA-66E7-4961-9521-CFDEF3128D4F}{E72C1B9A-D717-41C0-81A6-50EB56E80649}", L"{0977D092-2D95-4E43-8D42-9DDCC2545ED5}{E72C1B9A-D717-41C0-81A6-50EB56E80649}",
		L"{074B110F-7F58-4743-AEA5-12F15B5074ED}{B1EE676A-D9CD-4D2A-89A8-FA53EB9E480B}", L"{248D8A3B-6256-44D3-A018-2AC96C459F47}{B1EE676A-D9CD-4D2A-89A8-FA53EB9E480B}",
		L"{BCC782BC-6492-4C22-8C35-F5D72FE73C6E}{B1EE676A-D9CD-4D2A-89A8-FA53EB9E480B}"};
	/* Where the later calls of an engine begin when it lacks some of the first ones: a format after the renderers, and three calls for loose waves. */
	enum { FIRST_WITH_WAVES = 5, FIRST_WITH_FORMAT = 7, INITIALIZE = 5, SHUT_DOWN = 6, DO_WORK = 7, CATEGORY = 13, STOP = 14, SET_VOLUME = 15 };
	for (int version = 0; version < (int)ARRAYSIZE(versions); ++version) {
		WCHAR text[39];
		GUID id, face;
		void **engine = NULL;
		lstrcpynW(text, versions[version], ARRAYSIZE(text));
		CLSIDFromString(text, &id);
		CLSIDFromString(versions[version] + 38, &face);
		HRESULT status = CoCreateInstance(&id, NULL, CLSCTX_INPROC_SERVER, &face, (void **)&engine);
		note("version %d: %08x", version, status);
		/* The first one of Windows does not begin in a program of 64 bits. */
		if (FAILED(status) || (!version && sizeof(void *) == 8)) {
			note("\n");
			if (engine)
				((ULONG (WINAPI *)(void *))(*(void *const **)engine)[2])(engine);
			continue;
		}
		void *const *const calls = *(void *const **)engine;
		const int later = version >= FIRST_WITH_FORMAT, last = later + (version >= FIRST_WITH_WAVES ? 3 : 0);
		/* What the older ones had after these is nothing. */
		const struct { xact_parameters its; void *more[16]; } parameters = {{.look_ahead = 250}};
		note(" work %08x", ((HRESULT (WINAPI *)(void *))calls[DO_WORK + later])(engine));
		note(" begin %08x", ((HRESULT (WINAPI *)(void *, const void *))calls[INITIALIZE + later])(engine, &parameters));
		note(" work %08x", ((HRESULT (WINAPI *)(void *))calls[DO_WORK + later])(engine));
		for (int name = 0; name < 4; ++name) {
			static const char *const names[] = {"Global", "Default", "Music", "music"};
			note(" %s %d", names[name], ((WORD (WINAPI *)(void *, const char *))calls[CATEGORY + last])(engine, names[name]));
		}
		note(" stop %08x %08x", ((HRESULT (WINAPI *)(void *, WORD, DWORD))calls[STOP + last])(engine, 0, 0), ((HRESULT (WINAPI *)(void *, WORD, DWORD))calls[STOP + last])(engine, 9, 0));
		note(" volume %08x", ((HRESULT (WINAPI *)(void *, WORD, float))calls[SET_VOLUME + last])(engine, 1, 0.5f));
		note(" end %08x", ((HRESULT (WINAPI *)(void *))calls[SHUT_DOWN + later])(engine));
		note(" left %d\n", ((ULONG (WINAPI *)(void *))calls[2])(engine));
	}
}

/* ---- beginning ---- */

static xact_engine_face *new_engine(void)
{
	xact_engine_face *engine = NULL;
	CoCreateInstance(&engine_id, NULL, CLSCTX_INPROC_SERVER, &engine_face, (void **)&engine);
	return engine;
}

static xact_engine_face *begin(void)
{
	xact_engine_face *const engine = new_engine();
	const xact_parameters parameters = {.look_ahead = 250, .settings = project.data, .settings_size = project.size, .callback = hear};
	if (engine && FAILED(CALL(engine, initialize, &parameters))) {
		CALL(engine, release);
		return NULL;
	}
	return engine;
}

static void want(xact_engine_face *engine, BYTE type, BYTE flags, int context, xact_wanted_notice *out)
{
	xact_wanted_notice wanted = {.type = type, .flags = flags, .cue_index = XACT_NONE, .wave_index = XACT_NONE, .context = (void *)(INT_PTR)context};
	if (out)
		*out = wanted;
	CALL(engine, want_notice, &wanted);
}
static void want_all(xact_engine_face *engine)
{
	for (BYTE type = 1; type <= NOTICE_WAVE_BANK_INVALID; ++type)
		if (type != 10 && type != 11)
			want(engine, type, NOTICE_PERSISTS, 0, NULL);
}

static void test_begin(void)
{
	xact_engine_face *engine = new_engine();
	xact_parameters parameters = {.look_ahead = 250};
	xact_renderer renderer;
	WAVEFORMATEXTENSIBLE format;
	xact_sound_bank_face *bank = NULL;
	xact_wave_bank_face *wave_bank = NULL;
	xact_wanted_notice wanted = {.type = 1};
	IUnknown *other;
	WORD count = 0;
	float value = -1;
	note("faces: %08x", CALL(engine, query, &IID_IUnknown, (void **)&other));
	note(" %08x", CALL(engine, query, &IID_IClassFactory, (void **)&other));
	note("\n");
	CALL(engine, release);
	note("renderers: %08x", CALL(engine, renderer_count, &count));
	note(" %d", count > 0);
	note(" first %08x", CALL(engine, renderer_details, 0, &renderer));
	note(" %d", renderer.is_default);
	note(" past %08x\n", CALL(engine, renderer_details, count, &renderer));
	note("before: format %08x", CALL(engine, mix_format, &format));
	note(" sounds %08x", CALL(engine, sound_bank, sounds.data, sounds.size, 0, 0, &bank));
	note(" waves %08x", CALL(engine, memory_wave_bank, waves.data, waves.size, 0, 0, &wave_bank));
	note(" want %08x", CALL(engine, want_notice, &wanted));
	note(" %08x", CALL(engine, unwant_notice, &wanted));
	note(" category %d", CALL(engine, category, "Global"));
	note(" variable %d", CALL(engine, variable_index, "v1"));
	note(" value %08x", CALL(engine, set_variable, 0, 1));
	note(" %08x", CALL(engine, get_variable, 0, &value));
	note(" stop %08x", CALL(engine, stop, 0, 0));
	note(" pause %08x", CALL(engine, pause, 0, TRUE));
	note(" volume %08x", CALL(engine, set_volume, 0, 1));
	note(" end %08x\n", CALL(engine, shut_down));
	note("left %d\n", CALL(engine, release));
	for (int trouble = 0; trouble < 8; ++trouble) {
		static const char *const names[] = {"right", "magic", "version 47", "version 42", "tool", "sum", "platform", "cut"};
		/* Those of Windows cannot begin again once something was wrong. */
		engine = new_engine();
		CopyMemory(&spare, &project, sizeof spare);
		switch (trouble) {
		case 1: spare.data[0] ^= 1; break;
		case 2: spare.data[4] = 47; break;
		case 3: spare.data[4] = 42; break;
		case 4: spare.data[6] = 41; break;
		case 5: spare.data[8] ^= 1; break;
		case 6: spare.data[18] = 1; seal(&spare); break;
		case 7: spare.size = 100;
		}
		parameters.settings = spare.data;
		parameters.settings_size = spare.size;
		const HRESULT status = CALL(engine, initialize, &parameters);
		note("settings with %s: %08x", names[trouble], status);
		if (SUCCEEDED(status)) {
			note(" again %08x", CALL(engine, initialize, &parameters));
			note(" end %08x", CALL(engine, shut_down));
		}
		note(" left %d\n", CALL(engine, release));
	}
}

/* The engine and the voice of the program's own XAudio2 2.7. */
static void test_own_audio(void)
{
	void **audio = NULL, *mastering = NULL;
	xact_engine_face *const engine = new_engine();
	HRESULT status = CoCreateInstance(&old_audio_id, NULL, CLSCTX_INPROC_SERVER, &old_audio_face, (void **)&audio);
	note("own audio: %08x", status);
	if (SUCCEEDED(status)) {
		enum { INITIALIZE = 5, MASTERING = 10 };
		void *const *const calls = *(void *const **)audio;
		((HRESULT (WINAPI *)(void *, UINT32, UINT32))calls[INITIALIZE])(audio, 0, 0xffffffff);
		note(" voice %08x", ((HRESULT (WINAPI *)(void *, void **, UINT32, UINT32, UINT32, UINT32, void *))calls[MASTERING])(audio, &mastering, 0, 0, 0, 0, NULL));
		const xact_parameters parameters = {.look_ahead = 250, .audio = audio, .mastering = mastering};
		note(" begin %08x", CALL(engine, initialize, &parameters));
		note(" end %08x", CALL(engine, shut_down));
		note(" left %d", CALL(engine, release));
	}
	note("\n");
}

/* ---- names and values ---- */

static void test_values(xact_engine_face *engine)
{
	static const char *const names[] = {"NumCueInstances", "SpeedOfSound", "speedofsound", "v1", "V1", "v2", "v3", "v4", "none"};
	static const float tries[] = {11, 101, -5};
	float value;
	note("categories: %d", CALL(engine, category, "Global"));
	note(" %d", CALL(engine, category, "Default"));
	note(" %d", CALL(engine, category, "Music"));
	note(" %d", CALL(engine, category, "default"));
	note(" %d", CALL(engine, category, ""));
	note("\n");
	for (int at = 0; at < (int)ARRAYSIZE(names); ++at) {
		note("%s", names[at]);
		note(" %d", CALL(engine, variable_index, names[at]));
		note(" ");
	}
	note("\n");
	for (WORD at = 0; at < 13; ++at) {
		value = -1;
		note("value %d", at);
		note(": %08x", CALL(engine, get_variable, at, &value));
		note(" %08x", *(UINT32 *)&value);
		for (int each = 0; each < 3; ++each) {
			note(" %08x", CALL(engine, set_variable, at, tries[each]));
			CALL(engine, get_variable, at, &value);
			note(" %08x", *(UINT32 *)&value);
		}
		note("\n");
	}
	note("category calls: %08x", CALL(engine, stop, 3, 0));
	note(" %08x", CALL(engine, pause, 3, TRUE));
	note(" %08x", CALL(engine, set_volume, 3, 1));
	note(" %08x", CALL(engine, set_volume, 1, 2));
	note(" %08x", CALL(engine, set_volume, 1, -1));
	note(" %08x", CALL(engine, set_volume, 1, 1));
	note("\n");
}

/* ---- banks ---- */

static void show_wave_bank(const char *what, xact_wave_bank_face *bank)
{
	static const char *const names[] = {"mono", "packed", "MONO", "none"};
	DWORD state = 0xbad;
	WORD count = 0;
	note("%s", what);
	note(": %08x", CALL(bank, get_state, &state));
	note(" %x", state);
	note(" count %08x", CALL(bank, wave_count, &count));
	note(" %d", count);
	for (int at = 0; at < (int)ARRAYSIZE(names); ++at) {
		note(" %s", names[at]);
		note(" %d", CALL(bank, wave_index, names[at]));
	}
	note("\n");
	for (WORD at = 0; at <= count; ++at) {
		xact_wave_properties properties;
		memset(&properties, 0xcc, sizeof properties);
		note("wave %d", at);
		note(": %08x", CALL(bank, wave_properties, at, &properties));
		if (at < count)
			note(" '%s' %08x %d %d+%d %d", properties.name, properties.format, properties.duration, properties.loop.offset, properties.loop.length, properties.streaming);
		note("\n");
	}
}

static WCHAR file_name[MAX_PATH];
static HANDLE stream_file(void)
{
	DWORD done;
	GetTempPathW(MAX_PATH - 20, file_name);
	lstrcatW(file_name, L"xact-waves.xwb");
	HANDLE file = CreateFileW(file_name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, streamed.data, streamed.size, &done, NULL);
	CloseHandle(file);
	return CreateFileW(file_name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING, NULL);
}

static void test_banks(xact_engine_face *engine)
{
	xact_wave_bank_face *bank = NULL;
	xact_sound_bank_face *sound_bank = NULL;
	want_all(engine);
	for (int trouble = 0; trouble < 5; ++trouble) {
		static const char *const names[] = {"streaming flag", "magic", "version 47", "version 30", "cut"};
		CopyMemory(&spare, &waves, sizeof spare);
		switch (trouble) {
		case 0: CopyMemory(&spare, &streamed, sizeof spare); break;
		case 1: spare.data[0] ^= 1; break;
		case 2: spare.data[4] = 47; break;
		case 3: spare.data[4] = 30; break;
		case 4: spare.size = 60;
		}
		bank = NULL;
		note("waves with %s", names[trouble]);
		note(": %08x", CALL(engine, memory_wave_bank, spare.data, spare.size, 0, 0, &bank));
		note("\n");
		if (bank)
			CALL(bank, destroy);
	}
	for (int trouble = 0; trouble < 5; ++trouble) {
		static const char *const names[] = {"magic", "version 47", "tool", "sum", "platform"};
		CopyMemory(&spare, &sounds, sizeof spare);
		switch (trouble) {
		case 0: spare.data[0] ^= 1; break;
		case 1: spare.data[4] = 47; seal(&spare); break;
		case 2: spare.data[6] = 42; break;
		case 3: spare.data[8] ^= 1; break;
		case 4: spare.data[18] = 3; seal(&spare);
		}
		sound_bank = NULL;
		note("sounds with %s", names[trouble]);
		note(": %08x", CALL(engine, sound_bank, spare.data, spare.size, 0, 0, &sound_bank));
		note("\n");
		if (sound_bank)
			CALL(sound_bank, destroy);
	}
	work(engine, 0);
	heard_count = 0;
	note("waves: %08x\n", CALL(engine, memory_wave_bank, waves.data, waves.size, 0, 0, &bank));
	show_heard("before work");
	work(engine, 0);
	show_heard("after work");
	show_wave_bank("in memory", bank);
	note("gone: %08x\n", CALL(bank, destroy));
	show_heard("at once");
	const HANDLE file = stream_file();
	const xact_streaming from = {file, 0, 0, 16};
	bank = NULL;
	note("streamed: %08x\n", CALL(engine, streaming_wave_bank, &from, &bank));
	if (bank) {
		DWORD state = 0;
		for (int turn = 0; turn < 300 && !(state & XACT_PREPARED); ++turn) {
			work(engine, 10);
			CALL(bank, get_state, &state);
		}
		show_heard("streamed bank");
		show_wave_bank("streamed", bank);
		for (WORD at = 0; at < WAVES; ++at) {
			xact_wave_face *wave = NULL;
			note("streamed wave %d", at);
			note(": %08x", CALL(bank, prepare, at, 0, 0, 0, &wave));
			if (wave) {
				note(" %x", wait_for_wave(engine, wave, XACT_PREPARED));
				note(" play %08x", CALL(wave, play));
				note(" %x", wait_for_wave(engine, wave, XACT_STOPPED));
				note(" gone %08x", CALL(wave, destroy));
			}
			note("\n");
			show_heard("heard");
		}
		note("gone: %08x\n", CALL(bank, destroy));
	}
	CloseHandle(file);
	DeleteFileW(file_name);
	work(engine, 0);
	heard_count = 0;
	CALL(engine, unwant_notice, NULL);
}

/* ---- waves ---- */

static void test_waves(xact_engine_face *engine)
{
	static const float matrix[8] = {1, 0, 0, 1, 1, 1, 1, 1};
	xact_wave_bank_face *bank = NULL;
	xact_wave_face *wave = NULL, *second = NULL;
	xact_wave_instance_properties about;
	DWORD state = 0;
	WAVEFORMATEXTENSIBLE format = {0};
	CALL(engine, mix_format, &format);
	CALL(engine, memory_wave_bank, waves.data, waves.size, 0, 0, &bank);
	work(engine, 0);
	want_all(engine);
	note("past the end: %08x", CALL(bank, prepare, WAVES, 0, 0, 0, &wave));
	note(" %08x", CALL(bank, play, WAVES, 0, 0, 0, &wave));
	note(" %08x", CALL(bank, stop, WAVES, 0));
	note("\n");
	note("prepare: %08x", CALL(bank, prepare, WAVE_MONO, 0, 0, 2, &wave));
	note(" %x", state_of_wave(wave));
	memset(&about, 0xcc, sizeof about);
	note(" about %08x", CALL(wave, properties, &about));
	note(" '%s' %08x %d %d+%d %d %d", about.wave.name, about.wave.format, about.wave.duration, about.wave.loop.offset, about.wave.loop.length, about.wave.streaming, about.background);
	CALL(bank, get_state, &state);
	note(" bank %x\n", state);
	note("pause: %08x", CALL(wave, pause, TRUE));
	note(" %x", state_of_wave(wave));
	note(" play %08x", CALL(wave, play));
	note(" %x", state_of_wave(wave));
	note(" again %08x", CALL(wave, play));
	note(" go on %08x", CALL(wave, pause, FALSE));
	note(" %x\n", state_of_wave(wave));
	note("set: pitch %08x", CALL(wave, set_pitch, 100));
	note(" %08x", CALL(wave, set_pitch, 0));
	note(" volume %08x", CALL(wave, set_volume, 0.5f));
	note(" %08x", CALL(wave, set_volume, -1));
	note(" matrix %08x", CALL(wave, set_matrix, 1, 9, matrix));
	note(" %08x", CALL(wave, set_matrix, 9, 2, matrix));
	note(" %08x", CALL(wave, set_matrix, 0, 2, matrix));
	note("\n");
	CALL(wave, destroy);
	CALL(bank, prepare, WAVE_MONO, 0, 0, 2, &wave);
	CALL(wave, play);
	note("ends: %x", wait_for_wave(engine, wave, XACT_STOPPED));
	note(" play %08x", CALL(wave, play));
	note(" pause %08x", CALL(wave, pause, TRUE));
	note(" stop %08x", CALL(wave, stop, 0));
	note(" %x", state_of_wave(wave));
	note(" gone %08x", CALL(wave, destroy));
	note("\n");
	work(engine, 0);
	show_heard("looped wave");
	CALL(bank, get_state, &state);
	note("bank after: %x\n", state);
	for (int way = 0; way < 2; ++way) {
		note("without end: %08x", CALL(bank, play, WAVE_MONO, 0, 0, XACT_FOREVER, &wave));
		work(engine, 700);
		note(" %x", state_of_wave(wave));
		note(" stop %08x", CALL(wave, stop, way));
		note(" %x", wait_for_wave(engine, wave, XACT_STOPPED));
		note(" gone %08x\n", CALL(wave, destroy));
		heard_count = 0;
	}
	note("by index: %08x", CALL(bank, play, WAVE_BYTES, 0, 0, XACT_FOREVER, &wave));
	note(" %08x", CALL(bank, play, WAVE_STEREO, 0, 0, XACT_FOREVER, &second));
	work(engine, 50);
	note(" stop %08x", CALL(bank, stop, WAVE_BYTES, 1));
	note(" %x", wait_for_wave(engine, wave, XACT_STOPPED));
	note(" %x\n", state_of_wave(second));
	CALL(wave, destroy);
	CALL(second, destroy);
	work(engine, 0);
	heard_count = 0;
	note("left alone: %08x", CALL(bank, play, WAVE_PACKED, 0, 0, 0, NULL));
	for (int turn = 0; turn < 300; ++turn) {
		CALL(bank, get_state, &state);
		if (!(state & XACT_IN_USE))
			break;
		work(engine, 10);
	}
	note(" bank %x\n", state);
	show_heard("left alone");
	for (int offset = 0; offset < 4; ++offset) {
		static const struct { DWORD flags, at; } places[] = {{0, 1200}, {XACT_UNITS_MS, 100}, {0, 5000}, {XACT_UNITS_MS, 5000}};
		wave = NULL;
		note("from %d", places[offset].at);
		note("%s", places[offset].flags ? " ms" : "");
		note(": %08x", CALL(bank, prepare, WAVE_MONO, places[offset].flags, places[offset].at, 0, &wave));
		if (wave) {
			note(" %x", state_of_wave(wave));
			CALL(wave, play);
			note(" %x", wait_for_wave(engine, wave, XACT_STOPPED));
			CALL(wave, destroy);
		}
		note("\n");
	}
	/* A wave without a bank. */
	const xact_entry entry = {2400 << 4, wave_formats[WAVE_MONO], {0, 4800}, {0, 0}};
	spare.size = 0;
	put_samples(&spare, WAVE_MONO);
	work(engine, 0);
	heard_count = 0;
	wave = NULL;
	note("of memory: %08x", CALL(engine, wave_of_memory, 0, entry, NULL, spare.data, 0, 0, &wave));
	if (wave) {
		note(" %x", state_of_wave(wave));
		memset(&about, 0xcc, sizeof about);
		note(" about %08x", CALL(wave, properties, &about));
		note(" %08x %d %d+%d %d", about.wave.format, about.wave.duration, about.wave.loop.offset, about.wave.loop.length, about.wave.streaming);
		note(" play %08x", CALL(wave, play));
		note(" %x", wait_for_wave(engine, wave, XACT_STOPPED));
		note(" gone %08x", CALL(wave, destroy));
	}
	note("\n");
	show_heard("of memory");
	CALL(bank, prepare, WAVE_MONO, 0, 0, 0, &wave);
	work(engine, 0);
	heard_count = 0;
	note("bank with a wave: %08x\n", CALL(bank, destroy));
	show_heard("gone together");
	CALL(engine, unwant_notice, NULL);
}

/* ---- cues ---- */

static void show_cue(xact_cue_face *cue)
{
	xact_cue_instance_properties *about = NULL;
	note("about: %08x", CALL(cue, properties, &about));
	if (about) {
		note(" %x '%s' %d %d %d %d %d", about->attributes, about->cue.name, about->cue.interactive, about->cue.variable, about->cue.variations, about->cue.limit, about->cue.instances);
		note(" choice %d %d %08x %08x %d", about->variation.index, about->variation.weight, *(UINT32 *)&about->variation.low, *(UINT32 *)&about->variation.high, about->variation.linger);
		note(" sound %d %d %d %08x %d", about->sound.category, about->sound.priority, about->sound.pitch, *(UINT32 *)&about->sound.volume, about->sound.count);
		for (int at = 0; at < about->sound.count && at < 4; ++at) {
			const xact_track_properties *const track = about->sound.tracks + at;
			note(" track %d %d %d %d %d", track->duration, track->variations, track->channels, track->variation, track->loops);
		}
		CoTaskMemFree(about);
	}
	note("\n");
}

static void test_cues(xact_engine_face *engine)
{
	xact_wave_bank_face *wave_bank = NULL;
	xact_sound_bank_face *bank = NULL;
	xact_cue_face *cue = NULL, *second = NULL;
	xact_cue_properties about;
	WORD count = 0;
	DWORD state = 0xbad;
	float value;
	note("sounds: %08x\n", CALL(engine, sound_bank, sounds.data, sounds.size, 0, 0, &bank));
	if (!bank)
		return;
	CALL(bank, cue_count, &count);
	note("cues: %d", count);
	for (int at = 0; at < CUES; ++at)
		note(" %d", CALL(bank, cue_index, cue_names[at]));
	note(" %d", CALL(bank, cue_index, "C1"));
	note(" %d", CALL(bank, cue_index, "none"));
	note("\n");
	for (WORD at = 0; at <= CUES; ++at) {
		memset(&about, 0xcc, sizeof about);
		note("cue %d", at);
		note(": %08x", CALL(bank, cue_properties, at, &about));
		if (at < CUES)
			note(" '%s' %d %d %d %d %d", about.name, about.interactive, about.variable, about.variations, about.limit, about.instances);
		note("\n");
	}
	want_all(engine);
	cue = NULL;
	note("no waves: %08x", CALL(bank, prepare, CUE_PLAIN, 0, 0, &cue));
	note(" %08x\n", CALL(bank, play, CUE_PLAIN, 0, 0, NULL));
	CALL(engine, memory_wave_bank, waves.data, waves.size, 0, 0, &wave_bank);
	work(engine, 0);
	show_heard("no waves");
	note("past the end: %08x", CALL(bank, prepare, CUES, 0, 0, &cue));
	note(" %08x", CALL(bank, play, CUES, 0, 0, &cue));
	note(" %08x", CALL(bank, stop, CUES, 0));
	note("\n");
	for (WORD at = 0; at < CUES; ++at) {
		cue = NULL;
		note("prepare %d", at);
		note(": %08x", CALL(bank, prepare, at, 0, 0, &cue));
		if (!cue) {
			note("\n");
			continue;
		}
		note(" %x\n", state_of_cue(cue));
		show_cue(cue);
		note("gone %08x\n", CALL(cue, destroy));
	}
	work(engine, 0);
	show_heard("only prepared");
	/* From one end to the other. */
	static const BYTE whole[] = {CUE_PLAIN, CUE_TRACKS, CUE_MARKS, CUE_STOPS, CUE_ORDERED, CUE_ORDERED, CUE_ORDERED, CUE_ORDERED};
	for (int at = 0; at < (int)ARRAYSIZE(whole); ++at) {
		CALL(bank, prepare, whole[at], 0, 0, &cue);
		CALL(bank, get_state, &state);
		note("play %d", whole[at]);
		note(": %08x", CALL(cue, play));
		note(" bank %x", state);
		note(" again %08x", CALL(cue, play));
		note(" %x", wait_for_cue(engine, cue, XACT_STOPPED));
		note(" play %08x", CALL(cue, play));
		note(" stop %08x", CALL(cue, stop, 0));
		note(" pause %08x", CALL(cue, pause, TRUE));
		note("\n");
		if (at == 4 || at == 5)
			show_cue(cue);
		note("gone %08x\n", CALL(cue, destroy));
		work(engine, 0);
		show_heard("played");
	}
	/* Held up, and stopped in both ways. */
	for (int way = 0; way < 2; ++way) {
		CALL(bank, prepare, CUE_LOOP, 0, 0, &cue);
		note("loop: pause %08x", CALL(cue, pause, TRUE));
		note(" %x", state_of_cue(cue));
		note(" play %08x", CALL(cue, play));
		work(engine, 50);
		note(" %x", state_of_cue(cue));
		note(" go on %08x", CALL(cue, pause, FALSE));
		work(engine, 100);
		note(" %x", state_of_cue(cue));
		show_cue(cue);
		note("stop %08x", CALL(cue, stop, way));
		note(" %x\n", wait_for_cue(engine, cue, XACT_STOPPED));
		CALL(cue, destroy);
		work(engine, 0);
		heard_count = 0;
	}
	/* By category. */
	CALL(bank, play, CUE_LOOP, 0, 0, &cue);
	work(engine, 50);
	note("category: pause %08x", CALL(engine, pause, 2, TRUE));
	note(" %x", state_of_cue(cue));
	note(" %08x", CALL(engine, pause, 0, FALSE));
	note(" %x", state_of_cue(cue));
	note(" stop other %08x", CALL(engine, stop, 1, 1));
	work(engine, 50);
	note(" %x", state_of_cue(cue));
	note(" stop %08x", CALL(engine, stop, 0, 1));
	note(" %x\n", wait_for_cue(engine, cue, XACT_STOPPED));
	CALL(cue, destroy);
	/* No more than one. */
	for (int kind = CUE_FAILS; kind <= CUE_REPLACES; ++kind) {
		second = NULL;
		note("one of %d", kind);
		note(": %08x", CALL(bank, play, (WORD)kind, 0, 0, &cue));
		work(engine, 50);
		note(" two %08x", CALL(bank, play, (WORD)kind, 0, 0, &second));
		note(" %d", second != NULL);
		work(engine, 100);
		note(" %x", state_of_cue(cue));
		CALL(bank, cue_properties, (WORD)kind, &about);
		note(" now %d", about.instances);
		if (second) {
			note(" %x", state_of_cue(second));
			CALL(second, stop, 1);
			CALL(second, destroy);
		}
		CALL(bank, prepare, (WORD)kind, 0, 0, &second);
		if (second) {
			note(" later %08x", CALL(second, play));
			work(engine, 50);
			note(" %x", state_of_cue(second));
			CALL(second, destroy);
		}
		CALL(cue, destroy);
		note("\n");
		work(engine, 0);
		heard_count = 0;
	}
	/* By a value of its own. */
	CALL(bank, prepare, CUE_BY_VALUE, 0, 0, &cue);
	note("own values: %d", CALL(cue, variable_index, "v2"));
	note(" %d", CALL(cue, variable_index, "V2"));
	note(" %d", CALL(cue, variable_index, "v1"));
	note(" %d", CALL(cue, variable_index, "NumCueInstances"));
	note(" %d", CALL(cue, variable_index, "Distance"));
	note("\n");
	for (WORD at = 0; at < 12; ++at) {
		value = -1;
		note("own %d", at);
		note(": %08x", CALL(cue, get_variable, at, &value));
		note(" %08x", *(UINT32 *)&value);
		note(" set %08x", CALL(cue, set_variable, at, 1000000));
		CALL(cue, get_variable, at, &value);
		note(" %08x\n", *(UINT32 *)&value);
	}
	CALL(cue, set_variable, 8, 5);
	note("play %08x", CALL(cue, play));
	work(engine, 60);
	note(" %x ", state_of_cue(cue));
	show_cue(cue);
	CALL(cue, set_variable, 8, 50);
	work(engine, 60);
	note("changed %x ", state_of_cue(cue));
	show_cue(cue);
	note("ends %x\n", wait_for_cue(engine, cue, XACT_STOPPED));
	CALL(cue, destroy);
	work(engine, 0);
	show_heard("by value");
	/* Left to the engine. */
	note("left alone: %08x", CALL(bank, play, CUE_PLAIN, 0, 0, NULL));
	for (int turn = 0; turn < 300; ++turn) {
		CALL(bank, get_state, &state);
		if (!(state & XACT_IN_USE))
			break;
		work(engine, 10);
	}
	note(" bank %x\n", state);
	show_heard("left alone");
	/* The banks go while a cue plays. */
	CALL(bank, play, CUE_LOOP, 0, 0, &cue);
	work(engine, 50);
	heard_count = 0;
	note("waves gone: %08x\n", CALL(wave_bank, destroy));
	show_heard("waves gone");
	heard_count = 0;
	note("sounds gone: %08x\n", CALL(bank, destroy));
	show_heard("sounds gone");
	CALL(engine, unwant_notice, NULL);
}

/* ---- who is told ---- */

static void test_notices(xact_engine_face *engine)
{
	xact_wave_bank_face *first = NULL, *second = NULL;
	xact_wanted_notice wanted, other;
	note("wrong: %08x", CALL(engine, want_notice, NULL));
	for (int type = 0; type < 22; ++type) {
		const xact_wanted_notice each = {.type = (BYTE)type};
		note(" %08x", CALL(engine, want_notice, &each));
	}
	note(" none %08x\n", CALL(engine, unwant_notice, NULL));
	want(engine, NOTICE_WAVE_BANK_DESTROYED, NOTICE_PERSISTS, 1, &wanted);
	want(engine, NOTICE_WAVE_BANK_DESTROYED, 0, 2, &other);
	for (int turn = 0; turn < 3; ++turn) {
		CALL(engine, memory_wave_bank, waves.data, waves.size, 0, 0, &first);
		CALL(first, destroy);
	}
	show_heard("the last that asked");
	CALL(engine, want_notice, &wanted);
	CALL(engine, want_notice, &wanted);
	note("one of two: %08x\n", CALL(engine, unwant_notice, &wanted));
	CALL(engine, memory_wave_bank, waves.data, waves.size, 0, 0, &first);
	CALL(engine, memory_wave_bank, waves.data, waves.size, 0, 0, &second);
	CALL(engine, want_notice, &wanted);
	other.wave_bank = second;
	other.flags = NOTICE_PERSISTS;
	CALL(engine, want_notice, &other);
	CALL(first, destroy);
	CALL(second, destroy);
	show_heard("of one bank");
	CALL(engine, unwant_notice, NULL);
	work(engine, 0);
	show_heard("nobody");
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	/* The last release of an engine would have COM let go of them while threads of theirs still end. */
	LoadLibraryW(L"xactengine3_7.dll");
	LoadLibraryW(L"XAudio2_7.dll");
	make_settings(&project);
	make_sounds(&sounds, 46);
	make_waves(&waves, BANK_HAS_NAMES, 46);
	make_waves(&streamed, BANK_HAS_NAMES | BANK_STREAMING, 46);
	test_versions();
	test_begin();
	test_own_audio();
	xact_engine_face *const engine = begin();
	note("engine %d\n", engine != NULL);
	if (engine) {
		test_values(engine);
		test_notices(engine);
		test_banks(engine);
		test_waves(engine);
		test_cues(engine);
		note("end %08x", CALL(engine, shut_down));
		note(" left %d\n", CALL(engine, release));
	}
	measured_end();
}
