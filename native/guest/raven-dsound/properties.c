/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* CLSID_DirectSoundPrivate: the property set of dsconf.h that describes the devices, through which a program finds the wave device of a
 * DirectSound one. Its texts belong to the library, which outlives the call. */
#include "dsound_private.h"
#include <dsconf.h>

#ifndef E_PROP_ID_UNSUPPORTED
#define E_PROP_ID_UNSUPPORTED ((HRESULT)0x80070490)
#endif

/* Both widths of a text, as the narrow and the wide properties give it. */
struct text {
	char narrow[64];
	WCHAR wide[64];
};
#define TEXT_OF(text) {text, L"" text}

static struct endpoint {
	DIRECTSOUNDDEVICE_DATAFLOW flow;
	const GUID *guid;
	struct text name, module, path;
} endpoints[] = {
	{DIRECTSOUNDDEVICE_DATAFLOW_RENDER, &render_guid, TEXT_OF(RAVEN_SPEAKERS_NAME), TEXT_OF(RAVEN_SPEAKERS_ID), {"", L""}},
	{DIRECTSOUNDDEVICE_DATAFLOW_CAPTURE, &capture_guid, TEXT_OF(RAVEN_MICROPHONE_NAME), TEXT_OF(RAVEN_MICROPHONE_ID), {"", L""}},
};
#define ENDPOINTS (sizeof endpoints / sizeof *endpoints)

/* No device stands for the default one of the flow; the names of the default devices are taken as well. */
static struct endpoint *endpoint_of(const GUID *device, DIRECTSOUNDDEVICE_DATAFLOW flow)
{
	static const GUID none;
	GUID real;
	for (size_t index = 0; index < ENDPOINTS; ++index)
		if (same_guid(device, &none) ? endpoints[index].flow == flow
			: GetDeviceID(device, &real) == DS_OK && same_guid(&real, endpoints[index].guid))
			return &endpoints[index];
	return NULL;
}

/* There is one wave device each way, so both have the number zero. */
#define FILL(data, endpoint, member) \
	do { \
		(data)->Type = DIRECTSOUNDDEVICE_TYPE_WDM; \
		(data)->DataFlow = (endpoint)->flow; \
		(data)->DeviceId = *(endpoint)->guid; \
		(data)->Description = (endpoint)->name.member; \
		(data)->Module = (endpoint)->module.member; \
		(data)->Interface = (endpoint)->path.member; \
		(data)->WaveDeviceId = 0; \
	} while (0)

static void fill_first(DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_1_DATA *data, const struct endpoint *endpoint)
{
	memset(data, 0, sizeof *data);
	data->DeviceId = *endpoint->guid;
	memcpy(data->DescriptionA, endpoint->name.narrow, sizeof endpoint->name.narrow);
	memcpy(data->DescriptionW, endpoint->name.wide, sizeof endpoint->name.wide);
	memcpy(data->ModuleA, endpoint->module.narrow, sizeof endpoint->module.narrow);
	memcpy(data->ModuleW, endpoint->module.wide, sizeof endpoint->module.wide);
	data->Type = DIRECTSOUNDDEVICE_TYPE_WDM;
	data->DataFlow = endpoint->flow;
}

/* ---- The properties, each with the structure that asks and is answered ---- */

static HRESULT describe(ULONG property, void *data)
{
	DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_1_DATA *first = data;
	DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_A_DATA *narrow = data;
	DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_W_DATA *wide = data;
	struct endpoint *endpoint = property == DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_1
		? endpoint_of(&first->DeviceId, first->DataFlow) : endpoint_of(&wide->DeviceId, wide->DataFlow);
	if (!endpoint)
		return DSERR_NODRIVER;
	if (property == DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_1)
		fill_first(first, endpoint);
	else if (property == DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_A)
		FILL(narrow, endpoint, narrow);
	else
		FILL(wide, endpoint, wide);
	return DS_OK;
}

static HRESULT enumerate(ULONG property, const void *data)
{
	const DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_W_DATA *call = data;
	BOOL more = TRUE;
	if (!call->Callback)
		return DSERR_INVALIDPARAM;
	for (size_t index = 0; index < ENDPOINTS && more; ++index) {
		union {
			DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_1_DATA first;
			DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_A_DATA narrow;
			DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_W_DATA wide;
		} about;
		if (property == DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_1) {
			fill_first(&about.first, &endpoints[index]);
			more = ((const DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_1_DATA *)data)->Callback(&about.first, call->Context);
		} else if (property == DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_A) {
			FILL(&about.narrow, &endpoints[index], narrow);
			more = ((const DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_A_DATA *)data)->Callback(&about.narrow, call->Context);
		} else {
			FILL(&about.wide, &endpoints[index], wide);
			more = call->Callback(&about.wide, call->Context);
		}
	}
	return DS_OK;
}

/* The DirectSound device of a wave device, by the name waveOutGetDevCaps gives. */
static HRESULT map_name(ULONG property, void *data)
{
	DSPROPERTY_DIRECTSOUNDDEVICE_WAVEDEVICEMAPPING_W_DATA *wide = data;
	const char *narrow = ((DSPROPERTY_DIRECTSOUNDDEVICE_WAVEDEVICEMAPPING_A_DATA *)data)->DeviceName;
	if (!narrow)
		return DSERR_INVALIDPARAM;
	for (size_t index = 0; index < ENDPOINTS; ++index)
		if (endpoints[index].flow == wide->DataFlow && !(property == DSPROPERTY_DIRECTSOUNDDEVICE_WAVEDEVICEMAPPING_W
				? lstrcmpW(wide->DeviceName, endpoints[index].name.wide) : lstrcmpA(narrow, endpoints[index].name.narrow))) {
			wide->DeviceId = *endpoints[index].guid;
			return DS_OK;
		}
	return DSERR_INVALIDPARAM;
}

static ULONG size_of(ULONG property)
{
	switch (property) {
	case DSPROPERTY_DIRECTSOUNDDEVICE_WAVEDEVICEMAPPING_A:
	case DSPROPERTY_DIRECTSOUNDDEVICE_WAVEDEVICEMAPPING_W:
		return sizeof(DSPROPERTY_DIRECTSOUNDDEVICE_WAVEDEVICEMAPPING_W_DATA);
	case DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_1:
		return sizeof(DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_1_DATA);
	case DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_A:
	case DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_W:
		return sizeof(DSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_W_DATA);
	case DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_1:
	case DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_A:
	case DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_W:
		return sizeof(DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_W_DATA);
	default:
		return 0;
	}
}

/* ---- The object ---- */

typedef struct properties {
	IKsPropertySet IKsPropertySet_iface;
	LONG ref;
} properties;

static HRESULT WINAPI properties_QueryInterface(IKsPropertySet *iface, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same_guid(riid, &IID_IUnknown) || same_guid(riid, &IID_IKsPropertySet) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IKsPropertySet_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI properties_AddRef(IKsPropertySet *iface) { return InterlockedIncrement(&((properties *)iface)->ref); }

static ULONG WINAPI properties_Release(IKsPropertySet *iface)
{
	const ULONG left = InterlockedDecrement(&((properties *)iface)->ref);
	if (!left)
		FREE(iface);
	return left;
}

static HRESULT WINAPI properties_Get(IKsPropertySet *iface, REFGUID set, ULONG property, void *instance, ULONG instance_size, void *data,
	ULONG size, ULONG *returned)
{
	const ULONG needed = same_guid(set, &DSPROPSETID_DirectSoundDevice) ? size_of(property) : 0;
	HRESULT result;
	if (returned)
		*returned = 0;
	if (!needed)
		return E_PROP_ID_UNSUPPORTED;
	if (!data || size < needed)
		return DSERR_INVALIDPARAM;
	if (property == DSPROPERTY_DIRECTSOUNDDEVICE_WAVEDEVICEMAPPING_A || property == DSPROPERTY_DIRECTSOUNDDEVICE_WAVEDEVICEMAPPING_W)
		result = map_name(property, data);
	else if (needed == sizeof(DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_W_DATA))
		result = enumerate(property, data);
	else
		result = describe(property, data);
	if (SUCCEEDED(result) && returned)
		*returned = needed;
	return result;
}

static HRESULT WINAPI properties_Set(IKsPropertySet *iface, REFGUID set, ULONG property, void *instance, ULONG instance_size, void *data,
	ULONG size)
{
	return E_PROP_ID_UNSUPPORTED;
}

static HRESULT WINAPI properties_QuerySupport(IKsPropertySet *iface, REFGUID set, ULONG property, ULONG *support)
{
	if (!support)
		return E_POINTER;
	*support = same_guid(set, &DSPROPSETID_DirectSoundDevice) && size_of(property) ? KSPROPERTY_SUPPORT_GET : 0;
	return *support ? S_OK : E_PROP_ID_UNSUPPORTED;
}

static const IKsPropertySetVtbl properties_vtbl = {
	properties_QueryInterface, properties_AddRef, properties_Release, properties_Get, properties_Set, properties_QuerySupport,
};

HRESULT properties_create(REFIID riid, void **out)
{
	properties *self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->IKsPropertySet_iface.lpVtbl = &properties_vtbl;
	self->ref = 1;
	const HRESULT result = IKsPropertySet_QueryInterface(&self->IKsPropertySet_iface, riid, out);
	IKsPropertySet_Release(&self->IKsPropertySet_iface);
	return result;
}
