/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The stage of a film: its thread, its graph and its windows. */
#include "film.h"

#define WM_FILM (WM_USER + 1)

static const WCHAR control_name[] = L"RavenFilmControl", window_name[] = L"RavenFilm";

static HINSTANCE module_of(void)
{
	HMODULE found = NULL;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const WCHAR *)control_name, &found);
	return found;
}

/* ---- the graph ---- */

/* The time of a frame, from the pictures the renderer gets. */
static LONGLONG frame_time(IBaseFilter *renderer)
{
	IEnumPins *pins;
	IPin *pin;
	AM_MEDIA_TYPE type;
	LONGLONG time = 0;
	if (FAILED(IBaseFilter_EnumPins(renderer, &pins)))
		return 0;
	while (!time && IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		if (SUCCEEDED(IPin_ConnectionMediaType(pin, &type))) {
			/* The two video headers have the time at the same place. */
			if (type.pbFormat && type.cbFormat >= sizeof(VIDEOINFOHEADER))
				time = ((const VIDEOINFOHEADER *)type.pbFormat)->AvgTimePerFrame;
			CoTaskMemFree(type.pbFormat);
			if (type.pUnk)
				IUnknown_Release(type.pUnk);
		}
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return time;
}

static IBaseFilter *add_renderer(film *self)
{
	IBaseFilter *renderer;
	IVMRFilterConfig *config;
	if (FAILED(CoCreateInstance(&CLSID_VideoMixingRenderer, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&renderer)))
		return NULL;
	if (SUCCEEDED(IBaseFilter_QueryInterface(renderer, &IID_IVMRFilterConfig, (void **)&config))) {
		IVMRFilterConfig_SetRenderingMode(config, VMRMode_Windowless);
		IVMRFilterConfig_Release(config);
		if (SUCCEEDED(IGraphBuilder_AddFilter(self->graph, renderer, L"Pictures")) &&
			SUCCEEDED(IBaseFilter_QueryInterface(renderer, &IID_IVMRWindowlessControl, (void **)&self->picture)))
			return renderer;
	}
	IBaseFilter_Release(renderer);
	return NULL;
}

/* The bits of a pixel, as the header of the first stream of pictures of an AVI file has them. */
static int depth_of(const WCHAR *path)
{
	BYTE head[4096];
	DWORD got = 0;
	int depth = 0;
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return 0;
	if (!ReadFile(file, head, sizeof head, &got, NULL))
		got = 0;
	CloseHandle(file);
	BOOL pictures = FALSE;
	for (DWORD at = 0; at + 24 <= got && !depth; ++at) {
		pictures |= !memcmp(head + at, "strhvids", 4) && at + 12 <= got && !memcmp(head + at + 8, "vids", 4);
		if (pictures && !memcmp(head + at, "strf", 4))
			depth = head[at + 22] | head[at + 23] << 8;
	}
	return depth;
}

static MCIERROR load(film *self)
{
	LONGLONG duration = 0;
	LONG volume;
	if (GetFileAttributesW(self->path) == INVALID_FILE_ATTRIBUTES)
		return MCIERR_FILE_NOT_FOUND;
	if (FAILED(CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IGraphBuilder, (void **)&self->graph)))
		return MCIERR_CANNOT_LOAD_DRIVER;
	IBaseFilter *const renderer = add_renderer(self);
	if (FAILED(IGraphBuilder_RenderFile(self->graph, self->path, NULL)) ||
		FAILED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaControl, (void **)&self->media)) ||
		FAILED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaSeeking, (void **)&self->seeking)) ||
		FAILED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaEventEx, (void **)&self->events)) ||
		FAILED(IMediaSeeking_GetDuration(self->seeking, &duration))) {
		if (renderer)
			IBaseFilter_Release(renderer);
		return MCIERR_INVALID_FILE;
	}
	if (renderer) {
		if (FAILED(IVMRWindowlessControl_GetNativeVideoSize(self->picture, &self->size.cx, &self->size.cy, NULL, NULL)) || !self->size.cx) {
			/* Sound only: a renderer that gets nothing would have the graph wait for it. */
			IVMRWindowlessControl_Release(self->picture);
			self->picture = NULL;
			IGraphBuilder_RemoveFilter(self->graph, renderer);
		} else if (!(self->frame = frame_time(renderer))) {
			self->frame = 400000;
		}
		IBaseFilter_Release(renderer);
	}
	if (SUCCEEDED(IGraphBuilder_QueryInterface(self->graph, &IID_IBasicAudio, (void **)&self->sound)) && FAILED(IBasicAudio_get_Volume(self->sound, &volume))) {
		IBasicAudio_Release(self->sound);
		self->sound = NULL;
	}
	self->format = self->picture ? MCI_FORMAT_FRAMES : MCI_FORMAT_MILLISECONDS;
	if (!self->picture)
		self->frame = 10000;
	self->length = (DWORD)((duration + self->frame / 2) / self->frame);
	self->depth = IS_AVI ? depth_of(self->path) : 0;
	self->volume = IS_AVI && !self->sound ? 500 : 1000;
	return 0;
}

static void unload(film *self)
{
	if (self->media)
		IMediaControl_Stop(self->media);
	if (self->picture)
		IVMRWindowlessControl_Release(self->picture);
	if (self->sound)
		IBasicAudio_Release(self->sound);
	if (self->events)
		IMediaEventEx_Release(self->events);
	if (self->seeking)
		IMediaSeeking_Release(self->seeking);
	if (self->media)
		IMediaControl_Release(self->media);
	if (self->graph)
		IGraphBuilder_Release(self->graph);
}

/* ---- playing ---- */

DWORD film_position(film *self)
{
	LONGLONG now;
	if ((self->mode != MCI_MODE_PLAY && self->mode != MCI_MODE_PAUSE) || self->reverse || !self->seeking || FAILED(IMediaSeeking_GetCurrentPosition(self->seeking, &now)))
		return self->position;
	const LONGLONG at = now / self->frame;
	return at < self->from ? self->from : at > self->until ? self->until : (DWORD)at;
}

static void tell(film *self, UINT how)
{
	const HWND window = self->notified;
	self->notified = NULL;
	if (window)
		mciDriverNotify(window, self->id, how);
}

void film_halt(film *self, UINT how)
{
	if (self->mode == MCI_MODE_PLAY || self->mode == MCI_MODE_PAUSE) {
		self->position = film_position(self);
		IMediaControl_Pause(self->media);
	}
	self->mode = MCI_MODE_STOP;
	self->reverse = FALSE;
	film_fill_screen(self, FALSE);
	tell(self, how);
	SetEvent(self->idle);
}
