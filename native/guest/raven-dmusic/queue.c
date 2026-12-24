/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the messages of a performance on their way from the tracks through the tools to the ports, and the times they have. */
#include "play.h"

/* ---- messages ---- */

message *of_message(DMUS_PMSG *public) { return CONTAINING_RECORD(public, message, public); }

HRESULT new_message(DWORD size, DMUS_PMSG **out)
{
	message *const made = size >= sizeof(DMUS_PMSG) ? LocalAlloc(LPTR, FIELD_OFFSET(message, public) + (SIZE_T)size) : NULL;
	*out = made ? &made->public : NULL;
	if (!made)
		return size < sizeof(DMUS_PMSG) ? E_INVALIDARG : E_OUTOFMEMORY;
	made->size = made->public.dwSize = size;
	return S_OK;
}

HRESULT copy_message(const DMUS_PMSG *from, DMUS_PMSG **out)
{
	const HRESULT status = new_message(from->dwSize, out);
	if (FAILED(status))
		return status;
	memcpy(*out, from, from->dwSize);
	if ((*out)->pTool)
		IDirectMusicTool_AddRef((*out)->pTool);
	if ((*out)->pGraph)
		IDirectMusicGraph_AddRef((*out)->pGraph);
	if ((*out)->punkUser)
		IUnknown_AddRef((*out)->punkUser);
	return S_OK;
}

void drop_message(DMUS_PMSG *public)
{
	if (public->pTool)
		IDirectMusicTool_Release(public->pTool);
	if (public->pGraph)
		IDirectMusicGraph_Release(public->pGraph);
	if (public->punkUser)
		IUnknown_Release(public->punkUser);
	LocalFree(of_message(public));
}

void drop_messages(message **list)
{
	message *one;
	while ((one = *list)) {
		*list = one->next;
		drop_message(&one->public);
	}
}

void *track_message(state *state, DWORD type, DWORD size, DWORD track, MUSIC_TIME time, DWORD channel)
{
	DMUS_PMSG *made;
	if (FAILED(new_message(size, &made)))
		return NULL;
	made->dwType = type;
	made->mtTime = time;
	made->dwFlags = DMUS_PMSGF_MUSICTIME;
	made->dwPChannel = channel;
	made->dwVirtualTrackID = track;
	made->dwGroupID = 0xffffffff;
	(void)state;
	return made;
}

/* ---- times ---- */

/* The tempo in force at a time; a performance always has one change, from which on time counts. */
static const tempo_change *change_at(const performance *self, MUSIC_TIME time)
{
	DWORD index = self->tempo_count;
	while (index > 1 && self->tempos[index - 1].music > time)
		--index;
	return &self->tempos[index - 1];
}

/* The reference time of a tick: a minute over the 768 ticks of each beat. */
static double tick_of(const performance *self, double tempo) { return 60.0 * SECOND / DMUS_PPQ / (tempo * self->master_tempo); }

REFERENCE_TIME to_reference(performance *self, MUSIC_TIME time)
{
	const tempo_change *const change = change_at(self, time);
	return change->time + (REFERENCE_TIME)((double)(time - change->music) * tick_of(self, change->tempo));
}

MUSIC_TIME to_music(performance *self, REFERENCE_TIME time)
{
	DWORD index = self->tempo_count;
	double ticks;
	while (index > 1 && self->tempos[index - 1].time > time)
		--index;
	ticks = (double)(time - self->tempos[index - 1].time) / tick_of(self, self->tempos[index - 1].tempo);
	return self->tempos[index - 1].music + (MUSIC_TIME)(ticks < 0 ? ticks - 0.5 : ticks + 0.5);
}

double tempo_at(const performance *self, MUSIC_TIME time, MUSIC_TIME *next)
{
	const tempo_change *const change = change_at(self, time);
	if (next)
		*next = change + 1 < self->tempos + self->tempo_count ? change[1].music - time : 0;
	return change->tempo;
}

/* Sets the times that follow a change of the tempo right, those of the changes after it and of the messages under way. */
static void retime(performance *self, DWORD from)
{
	message *one, *list = self->queue;
	for (; from < self->tempo_count; ++from) {
		const tempo_change *const before = &self->tempos[from - 1];
		self->tempos[from].time = before->time + (REFERENCE_TIME)((double)(self->tempos[from].music - before->music) * tick_of(self, before->tempo));
	}
	self->queue = NULL;
	while ((one = list)) {
		message **place = &self->queue;
		list = one->next;
		if (one->public.dwFlags & DMUS_PMSGF_MUSICTIME && !(one->public.dwFlags & DMUS_PMSGF_LOCKTOREFTIME)) {
			const REFERENCE_TIME time = to_reference(self, one->public.mtTime);
			if (one->due)
				one->due += time - one->public.rtTime;
			one->public.rtTime = time;
		}
		while (*place && (*place)->due <= one->due)
			place = &(*place)->next;
		one->next = *place;
		*place = one;
	}
}

HRESULT set_tempo(performance *self, MUSIC_TIME time, double tempo, DWORD track)
{
	DWORD at = self->tempo_count;
	tempo_change *grown;
	if (!(tempo >= 1.0 && tempo <= 1000.0))
		return E_INVALIDARG;
	while (at > 1 && self->tempos[at - 1].music > time)
		--at;
	/* The changes that are over for everything under way are of no use any more. */
	if (at > 64) {
		memmove(self->tempos, self->tempos + at - 32, (self->tempo_count - (at - 32)) * sizeof *self->tempos);
		self->tempo_count -= at - 32;
		at = 32;
	}
	if (self->tempos[at - 1].music != time || !at) {
		const REFERENCE_TIME when = to_reference(self, time);
		if (!(grown = LocalReAlloc(self->tempos, (self->tempo_count + 1) * sizeof *grown, LMEM_MOVEABLE)))
			return E_OUTOFMEMORY;
		self->tempos = grown;
		memmove(grown + at + 1, grown + at, (self->tempo_count - at) * sizeof *grown);
		++self->tempo_count;
		grown[at].music = time;
		grown[at].time = when;
	} else {
		--at;
	}
	self->tempos[at].tempo = tempo;
	self->tempos[at].track = track;
	retime(self, at + 1);
	return S_OK;
}

/* ---- notifications ---- */

BOOL has_type(const GUID *types, DWORD count, REFGUID type)
{
	while (count)
		if (same(&types[--count], type))
			return TRUE;
	return FALSE;
}

HRESULT add_type(GUID **types, DWORD *count, REFGUID type)
{
	GUID *grown;
	if (!type)
		return E_POINTER;
	if (has_type(*types, *count, type))
		return S_FALSE;
	grown = *types ? LocalReAlloc(*types, (*count + 1) * sizeof *grown, LMEM_MOVEABLE) : LocalAlloc(LMEM_FIXED, sizeof *grown);
	if (!grown)
		return E_OUTOFMEMORY;
	grown[(*count)++] = *type;
	*types = grown;
	return S_OK;
}

HRESULT remove_type(GUID *types, DWORD *count, REFGUID type)
{
	DWORD index;
	if (!type)
		return E_POINTER;
	for (index = 0; index < *count; ++index)
		if (same(&types[index], type)) {
			types[index] = types[--*count];
			return S_OK;
		}
	return S_FALSE;
}

void notify(performance *self, state *state, REFGUID type, DWORD option, MUSIC_TIME time, DWORD first, DWORD second)
{
	DMUS_NOTIFICATION_PMSG *made;
	if (!has_type(self->types, self->type_count, type) && (!state || !has_type(state->segment->types, state->segment->type_count, type)))
		return;
	if (!(made = track_message(state, DMUS_PMSGT_NOTIFICATION, sizeof *made, state && state->count ? state->tracks[0].id : 0, time, 0)))
		return;
	made->dwFlags |= DMUS_PMSGF_TOOL_ATTIME;
	made->guidNotificationType = *type;
	made->dwNotificationOption = option;
	made->dwField1 = first;
	made->dwField2 = second;
	made->dwGroupID = 0xffffffff;
	if (state) {
		made->punkUser = (IUnknown *)state;
		thing_reference(&state->thing);
	}
	if (FAILED(send_message(self, (DMUS_PMSG *)made)))
		drop_message((DMUS_PMSG *)made);
}

/* ---- the way through the tools ---- */

HRESULT stamp_message(performance *self, DMUS_PMSG *public)
{
	const state *const state = state_of_track(self, public->dwVirtualTrackID);
	IDirectMusicGraph *const graphs[3] = {state ? state->segment->graph : NULL, state && state->path ? state->path->graph : NULL, self->graph};
	int index = 0;
	/* On from the graph it is in, or from the next one when no tool of that is left. */
	if (public->pGraph) {
		while (index < 3 && graphs[index] != public->pGraph)
			++index;
		index += !public->pTool;
	} else if (public->pTool) {
		IDirectMusicTool_Release(public->pTool);
		public->pTool = NULL;
	}
	for (; index < 3; ++index) {
		if (!graphs[index])
			continue;
		if (public->pGraph != graphs[index]) {
			if (public->pGraph)
				IDirectMusicGraph_Release(public->pGraph);
			if (public->pTool)
				IDirectMusicTool_Release(public->pTool);
			public->pTool = NULL;
			public->pGraph = graphs[index];
			IDirectMusicGraph_AddRef(public->pGraph);
		}
		if (IDirectMusicGraph_StampPMsg(graphs[index], public) == S_OK)
			return S_OK;
	}
	/* The output is what comes when no tool is left. */
	if (public->pTool)
		IDirectMusicTool_Release(public->pTool);
	if (public->pGraph)
		IDirectMusicGraph_Release(public->pGraph);
	public->pTool = NULL;
	public->pGraph = NULL;
	public->dwFlags &= ~(DMUS_PMSGF_TOOL_IMMEDIATE | DMUS_PMSGF_TOOL_QUEUE | DMUS_PMSGF_TOOL_ATTIME);
	public->dwFlags |= public->dwType == DMUS_PMSGT_NOTIFICATION || public->dwType == DMUS_PMSGT_STOP ? DMUS_PMSGF_TOOL_ATTIME : DMUS_PMSGF_TOOL_QUEUE;
	return S_OK;
}

/* A channel of a state is one of the channels of the path that the state plays on. */
static void place_message(performance *self, message *one)
{
	const state *const state = one->placed ? NULL : state_of_track(self, one->public.dwVirtualTrackID);
	one->placed = TRUE;
	if (state && state->path && state->path->first && one->public.dwPChannel < state->path->blocks * 16)
		one->public.dwPChannel += state->path->first * 16;
}

HRESULT send_message(performance *self, DMUS_PMSG *public)
{
	message *const one = of_message(public);
	message **place = &self->queue;
	if (!(public->dwFlags & (DMUS_PMSGF_REFTIME | DMUS_PMSGF_MUSICTIME)))
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (!self->ready) {
		LeaveCriticalSection(&self->lock);
		return DMUS_E_NO_MASTER_CLOCK;
	}
	if (!(public->dwFlags & DMUS_PMSGF_REFTIME))
		public->rtTime = to_reference(self, public->mtTime);
	else if (!(public->dwFlags & DMUS_PMSGF_MUSICTIME))
		public->mtTime = to_music(self, public->rtTime);
	public->dwFlags |= DMUS_PMSGF_REFTIME | DMUS_PMSGF_MUSICTIME;
	place_message(self, one);
	if (!public->pTool && !(public->dwFlags & (DMUS_PMSGF_TOOL_IMMEDIATE | DMUS_PMSGF_TOOL_QUEUE | DMUS_PMSGF_TOOL_ATTIME)))
		stamp_message(self, public);
	/* What is made after a change of the tempo counts on it already. */
	if (public->dwType == DMUS_PMSGT_TEMPO && !public->pTool) {
		set_tempo(self, public->mtTime, ((DMUS_TEMPO_PMSG *)public)->dblTempo, public->dwVirtualTrackID);
		LeaveCriticalSection(&self->lock);
		drop_message(public);
		return S_OK;
	}
	one->due = public->dwFlags & DMUS_PMSGF_TOOL_IMMEDIATE ? 0 :
		public->dwFlags & DMUS_PMSGF_TOOL_ATTIME ? public->rtTime : public->rtTime - (REFERENCE_TIME)self->bumper * 10000 - LATENCY;
	while (*place && (*place)->due <= one->due)
		place = &(*place)->next;
	one->next = *place;
	*place = one;
	if (self->queue == one)
		SetEvent(self->wake);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

void flush_state(performance *self, const state *state, MUSIC_TIME after)
{
	message **place = &self->queue, *one;
	DWORD index;
	const DWORD first = state->count ? state->tracks[0].id : 0;
	while ((one = *place)) {
		DMUS_PMSG *const public = &one->public;
		const BOOL sounds = public->dwType == DMUS_PMSGT_NOTE && !(((DMUS_NOTE_PMSG *)public)->bFlags & DMUS_NOTEF_NOTEON);
		if (!first || public->dwVirtualTrackID - first >= state->count || public->mtTime < after || public->dwType == DMUS_PMSGT_NOTIFICATION) {
			place = &one->next;
			continue;
		}
		*place = one->next;
		if (!sounds) {
			drop_message(public);
			continue;
		}
		/* The end of a note that sounds comes earlier instead. */
		public->mtTime = after;
		public->rtTime = to_reference(self, after);
		one->due = 0;
		one->next = self->queue;
		self->queue = one;
		if (place == &self->queue)
			place = &one->next;
	}
	for (index = self->tempo_count; index > 1; --index)
		if (self->tempos[index - 1].music >= after && self->tempos[index - 1].track - first < state->count) {
			memmove(&self->tempos[index - 1], &self->tempos[index], (self->tempo_count - index) * sizeof *self->tempos);
			--self->tempo_count;
			retime(self, index - 1);
		}
}

/* ---- the output ---- */

static void send_short(const route *to, REFERENCE_TIME time, BYTE status, BYTE first, BYTE second)
{
	engine_message(to->engine, time, to->group, (DWORD)(status | to->number) | (DWORD)first << 8 | (DWORD)second << 16);
}

static HRESULT play_note(performance *self, const route *to, DMUS_NOTE_PMSG *note)
{
	const int pitch = note->bMidiValue + to->transpose;
	if (pitch < 0 || pitch > 127)
		return DMUS_S_FREE;
	if (!(note->bFlags & DMUS_NOTEF_NOTEON)) {
		send_short(to, note->rtTime, 0x80, (BYTE)pitch, 0);
		return DMUS_S_FREE;
	}
	send_short(to, note->rtTime, 0x90, (BYTE)pitch, note->bVelocity);
	/* The end of it comes a little before the next one of the same pitch may begin. */
	note->bFlags &= ~DMUS_NOTEF_NOTEON;
	note->mtTime += max(note->mtDuration - 1, 1);
	note->rtTime = to_reference(self, note->mtTime);
	return DMUS_S_REQUEUE;
}

static float bend(float part, BYTE shape)
{
	switch (shape) {
	case DMUS_CURVES_INSTANT: return 1;
	case DMUS_CURVES_EXP: return part * part * part;
	case DMUS_CURVES_LOG: return 1 - (1 - part) * (1 - part) * (1 - part);
	case DMUS_CURVES_SINE: return part * part * (3 - 2 * part);
	default: return part;
	}
}

static void send_curve(const route *to, const DMUS_CURVE_PMSG *curve, REFERENCE_TIME time, int value)
{
	switch (curve->bType) {
	case DMUS_CURVET_PBCURVE: send_short(to, time, 0xe0, (BYTE)(value & 0x7f), (BYTE)(value >> 7 & 0x7f)); break;
	case DMUS_CURVET_CCCURVE: send_short(to, time, 0xb0, curve->bCCData & 0x7f, (BYTE)(value & 0x7f)); break;
	case DMUS_CURVET_MATCURVE: send_short(to, time, 0xd0, (BYTE)(value & 0x7f), 0); break;
	case DMUS_CURVET_PATCURVE: send_short(to, time, 0xa0, curve->bCCData & 0x7f, (BYTE)(value & 0x7f)); break;
	}
}

/* A curve is a row of steps, a hundredth of a second apart: the message comes back for each. */
static HRESULT play_curve(performance *self, const route *to, DMUS_CURVE_PMSG *curve)
{
	message *const one = of_message((DMUS_PMSG *)curve);
	REFERENCE_TIME end;
	float part;
	if (!one->began) {
		one->began = curve->rtTime;
		curve->mtOriginalStart = curve->mtTime;
	}
	end = to_reference(self, curve->mtOriginalStart + curve->mtDuration);
	part = end > one->began ? (float)(curve->rtTime - one->began) / (float)(end - one->began) : 1;
	if (part >= 1 || curve->bCurveShape == DMUS_CURVES_INSTANT) {
		send_curve(to, curve, curve->rtTime, curve->nEndValue);
		if (curve->bFlags & DMUS_CURVE_RESET)
			send_curve(to, curve, to_reference(self, curve->mtOriginalStart + curve->mtDuration + curve->mtResetDuration), curve->nResetValue);
		return DMUS_S_FREE;
	}
	send_curve(to, curve, curve->rtTime, curve->nStartValue + (int)((float)(curve->nEndValue - curve->nStartValue) * bend(part, curve->bCurveShape)));
	curve->rtTime = min(curve->rtTime + SECOND / 100, end);
	curve->mtTime = to_music(self, curve->rtTime);
	return DMUS_S_REQUEUE;
}

static void play_wave(const route *to, const DMUS_WAVE_PMSG *message)
{
	const wave *const wave = wave_of(message->punkUser);
	wave_start start = {.time = message->rtTime};
	if (!wave)
		return;
	if (message->bFlags & DMUS_WAVEF_OFF) {
		engine_stop_wave(to->engine, message->rtTime, message->dwVoiceID);
		return;
	}
	start.sound = wave->sound;
	start.from = (UINT)(message->rtStartOffset * wave->sound->rate / SECOND);
	start.frames = message->rtDuration ? (UINT)min(message->rtDuration * wave->sound->rate / SECOND + 1, 0x7fffffffLL) : wave->sound->frames;
	start.gain = power_of_two((float)message->lVolume / 602.06f);
	start.pitch = (float)message->lPitch;
	/* The track of a wave names it for the end of the state. */
	start.name = message->dwVirtualTrackID | 0x80000000;
	engine_wave(to->engine, to->group, to->number, &start);
}

static void queue_note(performance *self, DMUS_PMSG *public)
{
	message **place = &self->notes;
	while (*place)
		place = &(*place)->next;
	*place = of_message(public);
	(*place)->next = NULL;
	if (self->notify)
		SetEvent(self->notify);
}

/* A message for all channels, of the performance or of the path that its state plays on, becomes one for each. */
static void spread_message(performance *self, const DMUS_PMSG *public)
{
	const state *const state = public->dwPChannel == DMUS_PCHANNEL_BROADCAST_PERFORMANCE ? NULL : state_of_track(self, public->dwVirtualTrackID);
	const DWORD step = public->dwPChannel == DMUS_PCHANNEL_BROADCAST_GROUPS ? 16 : 1;
	DWORD block, channel;
	for (block = 0; block < self->block_count; ++block) {
		const DWORD number = self->blocks[block].number;
		if (state && state->path && number - state->path->first >= state->path->blocks)
			continue;
		for (channel = 0; channel < 16; channel += step) {
			DMUS_PMSG *copy;
			if (FAILED(copy_message(public, &copy)))
				return;
			copy->dwPChannel = number * 16 + channel;
			of_message(copy)->placed = TRUE;
			if (FAILED(send_message(self, copy)))
				drop_message(copy);
		}
	}
}

/* What the last tool does with a message; the lock is held. */
static HRESULT put_out(performance *self, DMUS_PMSG *public)
{
	const route *const to = route_of(self, public->dwPChannel);
	switch (public->dwType) {
	case DMUS_PMSGT_NOTIFICATION:
		queue_note(self, public);
		return S_OK;
	case DMUS_PMSGT_STOP: {
		state *const state = state_of(public->punkUser);
		segment *const segment = segment_of(public->punkUser);
		DWORD index;
		for (index = 0; index < self->state_count; ++index)
			if (self->states[index] == state || (segment && self->states[index]->segment == segment))
				end_state(self->states[index], public->mtTime);
		return DMUS_S_FREE;
	}
	}
	if (public->dwPChannel >= DMUS_PCHANNEL_ALL)
		spread_message(self, public);
	if (!to || !to->engine)
		return DMUS_S_FREE;
	switch (public->dwType) {
	case DMUS_PMSGT_NOTE: return play_note(self, to, (DMUS_NOTE_PMSG *)public);
	case DMUS_PMSGT_CURVE: return play_curve(self, to, (DMUS_CURVE_PMSG *)public);
	case DMUS_PMSGT_MIDI: {
		const DMUS_MIDI_PMSG *const midi = (DMUS_MIDI_PMSG *)public;
		send_short(to, public->rtTime, midi->bStatus & 0xf0, midi->bByte1 & 0x7f, midi->bByte2 & 0x7f);
		break;
	}
	case DMUS_PMSGT_PATCH: {
		const DMUS_PATCH_PMSG *const patch = (DMUS_PATCH_PMSG *)public;
		send_short(to, public->rtTime, 0xb0, 0, patch->byMSB & 0x7f);
		send_short(to, public->rtTime, 0xb0, 32, patch->byLSB & 0x7f);
		send_short(to, public->rtTime, 0xc0, patch->byInstrument & 0x7f, 0);
		break;
	}
	case DMUS_PMSGT_TRANSPOSE: route_of(self, public->dwPChannel)->transpose = ((DMUS_TRANSPOSE_PMSG *)public)->nTranspose; break;
	case DMUS_PMSGT_SYSEX: {
		const DMUS_SYSEX_PMSG *const exclusive = (DMUS_SYSEX_PMSG *)public;
		engine_exclusive(to->engine, public->rtTime, to->group, exclusive->abData,
			min(exclusive->dwLen, public->dwSize - (DWORD)FIELD_OFFSET(DMUS_SYSEX_PMSG, abData)));
		break;
	}
	case DMUS_PMSGT_WAVE: play_wave(to, (DMUS_WAVE_PMSG *)public); break;
	}
	return DMUS_S_FREE;
}

void deliver_due(performance *self)
{
	for (;;) {
		message *one;
		DMUS_PMSG *public;
		HRESULT status;
		EnterCriticalSection(&self->lock);
		one = self->queue;
		if (!one || one->due > clock_now()) {
			LeaveCriticalSection(&self->lock);
			return;
		}
		self->queue = one->next;
		one->next = NULL;
		public = &one->public;
		if (!public->pTool) {
			status = put_out(self, public);
			LeaveCriticalSection(&self->lock);
		} else {
			/* A tool of the program may wait for another thread of it. */
			IDirectMusicTool *const tool = public->pTool;
			LeaveCriticalSection(&self->lock);
			IDirectMusicTool_AddRef(tool);
			status = IDirectMusicTool_ProcessPMsg(tool, face_of(self), public);
			IDirectMusicTool_Release(tool);
		}
		if (status == DMUS_S_REQUEUE && SUCCEEDED(send_message(self, public)))
			continue;
		if (status != S_OK)
			drop_message(public);
	}
}
