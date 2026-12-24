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
