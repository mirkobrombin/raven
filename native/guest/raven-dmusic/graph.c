/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the row of tools that messages go through. */
#include "play.h"

typedef struct {
	IDirectMusicTool *tool;
	DWORD delivery, count;
	/* The channels that it takes messages of; NULL for all. */
	DWORD *channels;
	/* The types of messages that it takes; none for all. */
	DWORD *types, type_count;
} entry;

typedef struct {
	thing thing;
	CRITICAL_SECTION lock;
	entry *entries;
	DWORD count;
} graph;

static graph *of_graph(IDirectMusicGraph *self) { return (graph *)self; }

static BOOL takes(const entry *entry, const DMUS_PMSG *message)
{
	DWORD index;
	BOOL found = !entry->type_count;
	for (index = 0; !found && index < entry->type_count; ++index)
		found = entry->types[index] == message->dwType;
	if (!found)
		return FALSE;
	found = !entry->count || message->dwPChannel >= DMUS_PCHANNEL_ALL;
	for (index = 0; !found && index < entry->count; ++index)
		found = entry->channels[index] == message->dwPChannel;
	return found;
}

static HRESULT WINAPI graph_stamp(IDirectMusicGraph *self, DMUS_PMSG *message)
{
	graph *const mine = of_graph(self);
	DWORD at = 0;
	HRESULT status = DMUS_S_LAST_TOOL;
	if (!message)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	if (message->pTool) {
		while (at < mine->count && mine->entries[at].tool != message->pTool)
			++at;
		++at;
	}
	while (at < mine->count && !takes(&mine->entries[at], message))
		++at;
	if (message->pTool) {
		IDirectMusicTool_Release(message->pTool);
		message->pTool = NULL;
	}
	message->dwFlags &= ~(DMUS_PMSGF_TOOL_IMMEDIATE | DMUS_PMSGF_TOOL_QUEUE | DMUS_PMSGF_TOOL_ATTIME);
	if (at < mine->count) {
		message->pTool = mine->entries[at].tool;
		IDirectMusicTool_AddRef(message->pTool);
		message->dwFlags |= mine->entries[at].delivery;
		if (message->pGraph != self) {
			if (message->pGraph)
				IDirectMusicGraph_Release(message->pGraph);
			message->pGraph = self;
			IDirectMusicGraph_AddRef(message->pGraph);
		}
		status = S_OK;
	}
	LeaveCriticalSection(&mine->lock);
	return status;
}

static void drop_entry(entry *entry)
{
	IDirectMusicTool_Release(entry->tool);
	LocalFree(entry->channels);
	LocalFree(entry->types);
}
