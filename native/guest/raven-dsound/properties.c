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
