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
