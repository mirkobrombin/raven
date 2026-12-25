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
