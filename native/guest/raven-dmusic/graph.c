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

static HRESULT WINAPI graph_insert(IDirectMusicGraph *self, IDirectMusicTool *tool, DWORD *channels, DWORD count, LONG place)
{
	graph *const mine = of_graph(self);
	entry made = {.tool = tool, .delivery = DMUS_PMSGF_TOOL_IMMEDIATE}, *grown;
	DWORD index;
	if (!tool || (count && !channels))
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	for (index = 0; index < mine->count; ++index)
		if (mine->entries[index].tool == tool) {
			LeaveCriticalSection(&mine->lock);
			return DMUS_E_ALREADY_EXISTS;
		}
	grown = LocalAlloc(LPTR, (mine->count + 1) * sizeof *grown);
	if (!grown || (count && !(made.channels = LocalAlloc(LMEM_FIXED, count * sizeof(DWORD))))) {
		LocalFree(grown);
		LeaveCriticalSection(&mine->lock);
		return E_OUTOFMEMORY;
	}
	memcpy(made.channels, channels, count * sizeof(DWORD));
	made.count = count;
	IDirectMusicTool_AddRef(tool);
	IDirectMusicTool_Init(tool, self);
	if (FAILED(IDirectMusicTool_GetMsgDeliveryType(tool, &made.delivery)))
		made.delivery = DMUS_PMSGF_TOOL_IMMEDIATE;
	if (SUCCEEDED(IDirectMusicTool_GetMediaTypeArraySize(tool, &made.type_count)) && made.type_count &&
		(made.types = LocalAlloc(LPTR, made.type_count * sizeof(DWORD))) && FAILED(IDirectMusicTool_GetMediaTypes(tool, &made.types, made.type_count)))
		made.type_count = 0;
	if (!made.types)
		made.type_count = 0;
	/* A place below 0 counts from the end. */
	index = place < 0 ? (DWORD)max((LONG)mine->count + place + 1, 0) : min((DWORD)place, mine->count);
	memcpy(grown, mine->entries, index * sizeof *grown);
	grown[index] = made;
	memcpy(grown + index + 1, mine->entries + index, (mine->count - index) * sizeof *grown);
	LocalFree(mine->entries);
	mine->entries = grown;
	++mine->count;
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}

static HRESULT WINAPI graph_get(IDirectMusicGraph *self, DWORD index, IDirectMusicTool **out)
{
	graph *const mine = of_graph(self);
	HRESULT status = DMUS_E_NOT_FOUND;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&mine->lock);
	if (index < mine->count) {
		*out = mine->entries[index].tool;
		IDirectMusicTool_AddRef(*out);
		status = S_OK;
	}
	LeaveCriticalSection(&mine->lock);
	return status;
}

static HRESULT WINAPI graph_remove(IDirectMusicGraph *self, IDirectMusicTool *tool)
{
	graph *const mine = of_graph(self);
	HRESULT status = DMUS_E_NOT_FOUND;
	DWORD index;
	if (!tool)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	for (index = 0; index < mine->count; ++index)
		if (mine->entries[index].tool == tool) {
			drop_entry(&mine->entries[index]);
			memmove(&mine->entries[index], &mine->entries[index + 1], (--mine->count - index) * sizeof(entry));
			status = S_OK;
			break;
		}
	LeaveCriticalSection(&mine->lock);
	return status;
}

static IDirectMusicGraphVtbl graph_table = {IDENTITY(IDirectMusicGraph), graph_stamp, graph_insert, graph_get, graph_remove};

static void destroy_graph(thing *self)
{
	graph *const mine = (graph *)self;
	while (mine->count)
		drop_entry(&mine->entries[--mine->count]);
	LocalFree(mine->entries);
	DeleteCriticalSection(&mine->lock);
}

/* A file names its tools by their classes, in lists of their own. */
static HRESULT load_graph(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	chunk list, part, header;
	DWORD at = 0;
	(void)loader;
	if (whole->type != DMUS_FOURCC_TOOLGRAPH_FORM)
		return DMUS_E_DESCEND_CHUNK_FAIL;
	if (!find_chunk(whole, FOURCC_LIST, DMUS_FOURCC_TOOL_LIST, &list))
		return S_OK;
	while (next_chunk(&list, &at, &part)) {
		DMUS_IO_TOOL_HEADER about;
		IDirectMusicTool *tool;
		if (part.type != DMUS_FOURCC_TOOL_FORM || !find_chunk(&part, DMUS_FOURCC_TOOL_CHUNK, 0, &header))
			continue;
		read_struct(&header, &about, sizeof about);
		if (FAILED(CoCreateInstance(&about.guidClassID, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectMusicTool, (void **)&tool)))
			continue;
		if (about.cPChannels <= (header.size - min(header.size, (DWORD)FIELD_OFFSET(DMUS_IO_TOOL_HEADER, dwPChannels))) / sizeof(DWORD))
			graph_insert((IDirectMusicGraph *)self, tool, (DWORD *)(header.data + FIELD_OFFSET(DMUS_IO_TOOL_HEADER, dwPChannels)), about.cPChannels, about.lIndex);
		IDirectMusicTool_Release(tool);
	}
	return S_OK;
}

static const IID *const graph_faces[] = {&IID_IDirectMusicGraph, NULL};
static const kind graph_kind = {&CLSID_DirectMusicGraph, graph_faces, load_graph, destroy_graph, NULL};

HRESULT new_graph(REFIID iid, void **out)
{
	graph *const made = new_thing(sizeof *made, &graph_kind, &graph_table);
	if (made)
		InitializeCriticalSection(&made->lock);
	return hand_out(made, iid, out);
}
