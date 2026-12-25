/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The filters of qcap.dll and its builder of graphs: a film made here is written again to another file, and shown twice at once. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <cguid.h>
#include <dshow.h>
#include <vfw.h>
#include "made_film.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "save_film_answers.inc"
#endif

DEFINE_GUID(nothing_renderer, 0xc1f400a4, 0x3f08, 0x11d3, 0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37);

/* From a library beside this program when there is one, and else the class that is registered. */
static HRESULT make(REFCLSID id, REFIID iid, void *out)
{
	static HRESULT (WINAPI *give)(REFCLSID, REFIID, void **);
	static BOOL asked;
	IClassFactory *factory;
	*(void **)out = NULL;
	if (!asked) {
		asked = TRUE;
		if (GetFileAttributesW(L"qcap.dll") != INVALID_FILE_ATTRIBUTES)
			give = (void *)GetProcAddress(LoadLibraryW(L".\\qcap.dll"), "DllGetClassObject");
	}
	if (!give || FAILED(give(id, &IID_IClassFactory, (void **)&factory)))
		return CoCreateInstance(id, NULL, CLSCTX_INPROC_SERVER, iid, out);
	const HRESULT status = IClassFactory_CreateInstance(factory, NULL, iid, out);
	IClassFactory_Release(factory);
	return status;
}

static const char *kind_of(const GUID *id)
{
	static const struct { const GUID *id; const char *name; } known[] = {{&GUID_NULL, "null"}, {&MEDIATYPE_Stream, "stream"}, {&MEDIASUBTYPE_Avi, "avi"}, {&MEDIATYPE_Video, "video"}, {&MEDIATYPE_Audio, "audio"},
		{&FORMAT_None, "none"}, {&MEDIASUBTYPE_RGB24, "rgb24"}, {&FORMAT_VideoInfo, "videoinfo"}};
	for (int at = 0; at < (int)ARRAYSIZE(known); ++at)
		if (IsEqualGUID(known[at].id, id))
			return known[at].name;
	return "other";
}

static void show_pins(const char *what, IBaseFilter *filter)
{
	IEnumPins *pins = NULL;
	IPin *pin;
	note("%s:", what);
	if (FAILED(IBaseFilter_EnumPins(filter, &pins))) {
		note(" no pins\n");
		return;
	}
	while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_INFO about = {0};
		WCHAR *id = NULL;
		IPin *peer = NULL;
		IEnumMediaTypes *types = NULL;
		AM_MEDIA_TYPE *type;
		IPin_QueryPinInfo(pin, &about);
		if (about.pFilter)
			IBaseFilter_Release(about.pFilter);
		IPin_QueryId(pin, &id);
		note(" [%S|%S %d", about.achName, id, about.dir);
		CoTaskMemFree(id);
		const HRESULT joined = IPin_ConnectedTo(pin, &peer);
		note(" %x", (int)joined);
		if (peer)
			IPin_Release(peer);
		else if (SUCCEEDED(IPin_EnumMediaTypes(pin, &types))) {
			while (IEnumMediaTypes_Next(types, 1, &type, NULL) == S_OK) {
				note(" %s", kind_of(&type->majortype));
				note("/%s", kind_of(&type->subtype));
				note("/%s", kind_of(&type->formattype));
				CoTaskMemFree(type->pbFormat);
				CoTaskMemFree(type);
			}
			IEnumMediaTypes_Release(types);
		}
		note("]");
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	note("\n");
}

/* ---- what each filter says of itself ---- */
