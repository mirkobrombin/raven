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

static void destroy_path(thing *self)
{
	path *const mine = (path *)self;
	if (mine->performance) {
		EnterCriticalSection(&mine->performance->lock);
		if (mine->port)
			remove_routes(mine->performance, mine->port);
		LeaveCriticalSection(&mine->performance->lock);
		if (mine->holds)
			thing_release(&mine->performance->thing);
	}
	if (mine->graph)
		IDirectMusicGraph_Release(mine->graph);
	if (mine->port)
		IDirectMusicPort_Release(mine->port);
}

static const IID *const path_faces[] = {&IID_IDirectMusicAudioPath, NULL};
static const kind path_kind = {.faces = path_faces, .destroy = destroy_path};

HRESULT new_path(performance *self, DWORD type, DWORD channels, BOOL active, path **out)
{
	DMUS_PORTPARAMS params = {.dwSize = sizeof params, .dwValidParams = DMUS_PORTPARAMS_CHANNELGROUPS | DMUS_PORTPARAMS_AUDIOCHANNELS};
	path *made;
	DWORD index;
	HRESULT status;
	*out = NULL;
	if (type != DMUS_APATH_SHARED_STEREOPLUSREVERB && type != DMUS_APATH_DYNAMIC_3D && type != DMUS_APATH_DYNAMIC_MONO && type != DMUS_APATH_DYNAMIC_STEREO)
		return E_INVALIDARG;
	if (!(made = new_thing(sizeof *made, &path_kind, &path_table)))
		return E_OUTOFMEMORY;
	made->blocks = max((channels + 15) / 16, 1u);
	params.dwChannelGroups = made->blocks;
	params.dwAudioChannels = type == DMUS_APATH_DYNAMIC_3D || type == DMUS_APATH_DYNAMIC_MONO ? 1 : 2;
	if (FAILED(status = new_port(self->output, &params, type == DMUS_APATH_DYNAMIC_3D, &made->port))) {
		thing_release(&made->thing);
		return status;
	}
	made->performance = self;
	/* The channels of the usual path are the first ones of the performance. */
	if (out != &self->usual) {
		thing_reference(&self->thing);
		made->holds = TRUE;
		made->first = self->next_block;
		self->next_block += made->blocks;
	}
	for (index = 0; index < made->blocks; ++index)
		if (!add_block(self, made->first + index, made->port, index + 1)) {
			thing_release(&made->thing);
			return E_OUTOFMEMORY;
		}
	engine_volume(engine_of(made->port), power_of_two((float)self->master_volume / 602.06f), 0);
	if (active)
		path_activate((IDirectMusicAudioPath *)made, TRUE);
	*out = made;
	return S_OK;
}

path *path_of(performance *self, IUnknown *face)
{
	path *mine;
	state *state;
	if (!face)
		return self->usual;
	if ((mine = known(face, &path_kind)))
		return mine;
	return (state = state_of(face)) ? state->path : NULL;
}

/* ---- what a file says about a path ---- */

typedef struct {
	thing thing;
	DWORD type, channels;
} config;

static IUnknownVtbl config_table = {IDENTITY(IUnknown)};

static HRESULT load_config(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	config *const mine = (config *)self;
	chunk ports, port, part, buffer;
	DWORD at = 0, last = 0;
	(void)loader;
	if (whole->type != DMUS_FOURCC_AUDIOPATH_FORM)
		return DMUS_E_DESCEND_CHUNK_FAIL;
	if (!find_chunk(whole, FOURCC_LIST, DMUS_FOURCC_PORTCONFIGS_LIST, &ports))
		return S_OK;
	while (next_chunk(&ports, &at, &port)) {
		DMUS_IO_PORTCONFIG_HEADER about;
		DWORD inside = 0;
		if (port.type != DMUS_FOURCC_PORTCONFIG_LIST || !find_chunk(&port, DMUS_FOURCC_PORTCONFIG_ITEM, 0, &part))
			continue;
		read_struct(&part, &about, sizeof about);
		last = max(last, about.dwPChannelBase + about.dwPChannelCount);
		if (!find_chunk(&port, FOURCC_LIST, DMUS_FOURCC_DSBUFFER_LIST, &part))
			continue;
		while (next_chunk(&part, &inside, &buffer)) {
			chunk described;
			DWORD flags[2] = {0};
			if (buffer.type != DMUS_FOURCC_DSBC_FORM || !find_chunk(&buffer, DMUS_FOURCC_DSBD_CHUNK, 0, &described))
				continue;
			read_struct(&described, flags, sizeof flags);
			if (flags[0] & DSBCAPS_CTRL3D)
				mine->type = DMUS_APATH_DYNAMIC_3D;
		}
	}
	mine->channels = min(max(last, 16u), 1024u);
	return S_OK;
}

static const IID *const config_faces[] = {&IID_IUnknown, NULL};
static const kind config_kind = {&CLSID_DirectMusicAudioPathConfig, config_faces, load_config, NULL, NULL};

HRESULT new_config(REFIID iid, void **out)
{
	config *const made = new_thing(sizeof *made, &config_kind, &config_table);
	if (made) {
		made->type = DMUS_APATH_DYNAMIC_STEREO;
		made->channels = 16;
	}
	return hand_out(made, iid, out);
}

void read_config(IUnknown *face, DWORD *type, DWORD *channels)
{
	const config *mine;
	const segment *const from = segment_of(face);
	IUnknown *own = NULL;
	if (from && from->config)
		face = from->config;
	/* Another interface of the object may have been handed over. */
	if (face && SUCCEEDED(IUnknown_QueryInterface(face, &IID_IUnknown, (void **)&own)))
		IUnknown_Release(own);
	mine = known(own, &config_kind);
	*type = mine ? mine->type : DMUS_APATH_DYNAMIC_STEREO;
	*channels = mine ? mine->channels : 16;
}
