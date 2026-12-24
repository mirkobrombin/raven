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
