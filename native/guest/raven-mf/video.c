/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the object that makes the video renderer of evr.dll later, with the parts the program chose for it. */
#include "mf.h"
#include <evr.h>

/* Not in every version of mfidl.h. */
static const GUID video_window = {0x9a2dbbdd, 0xf57e, 0x4162, {0x82, 0xb9, 0x68, 0x31, 0x37, 0x76, 0x82, 0xd3}};
enum { MAY_FAIL = 1 };

static HRESULT renderer_of_library(REFIID iid, void **out)
{
	typedef HRESULT WINAPI create(REFIID iid, void **out);
	/* It stays, because the renderer is its code. */
	const HMODULE library = LoadLibraryW(L"evr.dll");
	create *const make = library ? (create *)(void *)GetProcAddress(library, "MFCreateVideoRenderer") : NULL;
	return make ? make(iid, out) : HRESULT_FROM_WIN32(GetLastError());
}

/* The part named by an activation object or by a class, or NULL. A part that cannot be made is left out when the program allows it. */
static HRESULT custom_part(IMFAttributes *attributes, REFGUID activate_key, REFGUID class_key, REFGUID flags_key, REFIID iid, void **out)
{
	IMFActivate *activate;
	UINT32 flags = 0;
	CLSID class;
	HRESULT status;
	*out = NULL;
	if (SUCCEEDED(IMFAttributes_GetUnknown(attributes, activate_key, &IID_IMFActivate, (void **)&activate))) {
		status = IMFActivate_ActivateObject(activate, iid, out);
		IMFActivate_Release(activate);
	} else if (SUCCEEDED(IMFAttributes_GetGUID(attributes, class_key, &class)))
		status = CoCreateInstance(&class, NULL, CLSCTX_INPROC_SERVER, iid, out);
	else
		return S_OK;
	/* The flag has the same value for both parts. */
	IMFAttributes_GetUINT32(attributes, flags_key, &flags);
	return FAILED(status) && flags & MAY_FAIL ? S_OK : status;
}

static HRESULT set_window(IMFVideoRenderer *renderer, HWND window)
{
	IMFVideoDisplayControl *control;
	HRESULT status;
	if (!window)
		return S_OK;
	if (SUCCEEDED(status = MFGetService((IUnknown *)renderer, &MR_VIDEO_RENDER_SERVICE, &IID_IMFVideoDisplayControl, (void **)&control))) {
		status = IMFVideoDisplayControl_SetVideoWindow(control, window);
		IMFVideoDisplayControl_Release(control);
	}
	return status;
}

static HRESULT make_video(IMFAttributes *attributes, IUnknown *with, IUnknown **out)
{
	IMFVideoRenderer *renderer;
	IMFTransform *mixer = NULL;
	IMFVideoPresenter *presenter = NULL;
	UINT64 window = 0;
	HRESULT status = renderer_of_library(&IID_IMFVideoRenderer, (void **)&renderer);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = custom_part(attributes, &MF_ACTIVATE_CUSTOM_VIDEO_MIXER_ACTIVATE, &MF_ACTIVATE_CUSTOM_VIDEO_MIXER_CLSID,
			&MF_ACTIVATE_CUSTOM_VIDEO_MIXER_FLAGS, &IID_IMFTransform, (void **)&mixer)) &&
		SUCCEEDED(status = custom_part(attributes, &MF_ACTIVATE_CUSTOM_VIDEO_PRESENTER_ACTIVATE, &MF_ACTIVATE_CUSTOM_VIDEO_PRESENTER_CLSID,
			&MF_ACTIVATE_CUSTOM_VIDEO_PRESENTER_FLAGS, &IID_IMFVideoPresenter, (void **)&presenter)) &&
		SUCCEEDED(status = IMFVideoRenderer_InitializeRenderer(renderer, mixer, presenter))) {
		IMFAttributes_GetUINT64(attributes, &video_window, &window);
		/* A presenter of the program's own may not take a window. */
		if (FAILED(status = set_window(renderer, (HWND)(ULONG_PTR)window)) && presenter)
			status = S_OK;
	}
	if (mixer)
		IMFTransform_Release(mixer);
	if (presenter)
		IMFVideoPresenter_Release(presenter);
	if (SUCCEEDED(status))
		status = IMFVideoRenderer_QueryInterface(renderer, &IID_IMFMediaSink, (void **)out);
	IMFVideoRenderer_Release(renderer);
	return status;
}

static void shut_video(IUnknown *sink) { IMFMediaSink_Shutdown((IMFMediaSink *)sink); }

EXPORT HRESULT WINAPI MFCreateVideoRendererActivate(HWND window, IMFActivate **out)
{
	static const maker renderers = {make_video, shut_video};
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (SUCCEEDED(status = make_activate(NULL, &renderers, NULL, out)))
		IMFActivate_SetUINT64(*out, &video_window, (UINT64)(ULONG_PTR)window);
	return status;
}
