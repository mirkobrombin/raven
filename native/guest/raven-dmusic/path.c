/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: audio paths, each with a port and a buffer of DirectSound of its own, and what files say about them. */
#include "play.h"

static path *of_path(IDirectMusicAudioPath *self) { return (path *)self; }

static HRESULT query(IUnknown *face, REFIID iid, void **out) { return face ? IUnknown_QueryInterface(face, iid, out) : DMUS_E_NOT_FOUND; }

/* The graph of a place, which is made when a program first asks for it. */
static HRESULT graph_in(IDirectMusicGraph **place, REFIID iid, void **out)
{
	HRESULT status = S_OK;
	if (!*place)
		status = new_graph(&IID_IDirectMusicGraph, (void **)place);
	return FAILED(status) ? status : query((IUnknown *)*place, iid, out);
}

static HRESULT tool_in(IDirectMusicGraph *graph, REFGUID object, DWORD index, REFIID iid, void **out)
{
	IDirectMusicTool *tool;
	DWORD at;
	if (!graph)
		return DMUS_E_NOT_FOUND;
	for (at = 0; IDirectMusicGraph_GetTool(graph, at, &tool) == S_OK; ++at) {
		IPersist *persist;
		CLSID identity;
		BOOL fits = same(object, &GUID_DirectMusicAllTypes);
		HRESULT status;
		if (!fits && SUCCEEDED(IDirectMusicTool_QueryInterface(tool, &IID_IPersist, (void **)&persist))) {
			fits = SUCCEEDED(IPersist_GetClassID(persist, &identity)) && same(&identity, object);
			IPersist_Release(persist);
		}
		status = fits && !index-- ? IDirectMusicTool_QueryInterface(tool, iid, out) : S_FALSE;
		IDirectMusicTool_Release(tool);
		if (status != S_FALSE)
			return status;
	}
	return DMUS_E_NOT_FOUND;
}

static HRESULT primary_buffer(performance *self, REFIID iid, void **out)
{
	const DSBUFFERDESC wanted = {.dwSize = sizeof wanted, .dwFlags = DSBCAPS_PRIMARYBUFFER | DSBCAPS_CTRL3D};
	IDirectSoundBuffer *buffer;
	HRESULT status = IDirectSound_CreateSoundBuffer(self->output, &wanted, &buffer, NULL);
	if (FAILED(status))
		return status;
	status = IDirectSoundBuffer_QueryInterface(buffer, iid, out);
	IDirectSoundBuffer_Release(buffer);
	return status;
}

HRESULT object_in_path(performance *self, state *state, path *path, DWORD channel, DWORD stage, DWORD buffer, REFGUID object, DWORD index, REFGUID iid, void **out)
{
	HRESULT status = DMUS_E_NOT_FOUND;
	if (!object || !iid || !out)
		return E_POINTER;
	*out = NULL;
	(void)channel, (void)buffer;
	EnterCriticalSection(&self->lock);
	switch (stage) {
	case DMUS_PATH_SEGMENT:
		if (state)
			status = query((IUnknown *)state->segment, iid, out);
		break;
	case DMUS_PATH_SEGMENT_TRACK: {
		IDirectMusicTrack *track;
		if (state && SUCCEEDED(status = IDirectMusicSegment_GetTrack((IDirectMusicSegment *)state->segment, object, ~0u, index, &track))) {
			status = IDirectMusicTrack_QueryInterface(track, iid, out);
			IDirectMusicTrack_Release(track);
		}
		break;
	}
	case DMUS_PATH_SEGMENT_GRAPH:
		if (state)
			status = graph_in(&state->segment->graph, iid, out);
		break;
	case DMUS_PATH_SEGMENT_TOOL:
		if (state)
			status = tool_in(state->segment->graph, object, index, iid, out);
		break;
	case DMUS_PATH_AUDIOPATH: status = query((IUnknown *)path, iid, out); break;
	case DMUS_PATH_AUDIOPATH_GRAPH:
		if (path)
			status = graph_in(&path->graph, iid, out);
		break;
	case DMUS_PATH_AUDIOPATH_TOOL:
		if (path)
			status = tool_in(path->graph, object, index, iid, out);
		break;
	case DMUS_PATH_PERFORMANCE: status = query((IUnknown *)self, iid, out); break;
	case DMUS_PATH_PERFORMANCE_GRAPH: status = graph_in(&self->graph, iid, out); break;
	case DMUS_PATH_PERFORMANCE_TOOL: status = tool_in(self->graph, object, index, iid, out); break;
	case DMUS_PATH_PORT: status = path && !index ? query((IUnknown *)path->port, iid, out) : DMUS_E_NOT_FOUND; break;
	case DMUS_PATH_BUFFER: status = path && !index ? query((IUnknown *)buffer_of(path->port), iid, out) : DMUS_E_NOT_FOUND; break;
	case DMUS_PATH_PRIMARY_BUFFER: status = self->output ? primary_buffer(self, iid, out) : DMUS_E_NOT_INIT; break;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- IDirectMusicAudioPath ---- */

static HRESULT WINAPI path_object(IDirectMusicAudioPath *self, DWORD channel, DWORD stage, DWORD buffer, REFGUID object, DWORD index, REFGUID iid, void **out)
{
	path *const mine = of_path(self);
	return mine->performance ? object_in_path(mine->performance, NULL, mine, channel, stage, buffer, object, index, iid, out) : DMUS_E_NOT_INIT;
}

static HRESULT WINAPI path_activate(IDirectMusicAudioPath *self, BOOL active)
{
	path *const mine = of_path(self);
	if (mine->active == !!active)
		return S_FALSE;
	mine->active = !!active;
	return IDirectMusicPort_Activate(mine->port, active);
}

static HRESULT WINAPI path_volume(IDirectMusicAudioPath *self, LONG volume, DWORD time)
{
	path *const mine = of_path(self);
	performance *const whole = mine->performance;
	DWORD index;
	if (volume > 0 || volume < -9600)
		return E_INVALIDARG;
	if (!whole)
		return DMUS_E_NOT_INIT;
	EnterCriticalSection(&whole->lock);
	for (index = 0; index < whole->block_count; ++index)
		if (whole->blocks[index].number - mine->first < mine->blocks)
			whole->blocks[index].volume = volume;
	engine_volume(engine_of(mine->port), power_of_two((float)(whole->master_volume + volume) / 602.06f), (float)time / 1000.0f);
	LeaveCriticalSection(&whole->lock);
	return S_OK;
}

static HRESULT WINAPI path_channel(IDirectMusicAudioPath *self, DWORD channel, DWORD *out)
{
	const path *const mine = of_path(self);
	if (!out)
		return E_POINTER;
	if (channel >= mine->blocks * 16 && channel < DMUS_PCHANNEL_ALL)
		return DMUS_E_NOT_FOUND;
	*out = channel < DMUS_PCHANNEL_ALL ? mine->first * 16 + channel : channel;
	return S_OK;
}

static IDirectMusicAudioPathVtbl path_table = {IDENTITY(IDirectMusicAudioPath), path_object, path_activate, path_volume, path_channel};
