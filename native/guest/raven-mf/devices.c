/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the capture devices, each an object that makes its media source. The host offers no cameras. */
#include "mf.h"
#include <functiondiscoverykeys_devpkey.h>

/* ---- opening ---- */

static HRESULT make_enumerator(IMMDeviceEnumerator **out)
{
	return CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER, &IID_IMMDeviceEnumerator, (void **)out);
}

/* The endpoint the attributes name, else the default one for the role they give. */
static HRESULT find_endpoint(IMFAttributes *wanted, IMMDevice **out)
{
	IMMDeviceEnumerator *devices;
	WCHAR *id;
	UINT32 length, role = eMultimedia;
	HRESULT status = make_enumerator(&devices);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(IMFAttributes_GetAllocatedString(wanted, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_ENDPOINT_ID, &id, &length))) {
		status = IMMDeviceEnumerator_GetDevice(devices, id, out);
		CoTaskMemFree(id);
	} else {
		IMFAttributes_GetUINT32(wanted, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_ROLE, &role);
		status = IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eCapture, role, out);
	}
	IMMDeviceEnumerator_Release(devices);
	return status;
}

EXPORT HRESULT WINAPI MFCreateDeviceSource(IMFAttributes *wanted, IMFMediaSource **out)
{
	IMMDevice *device;
	GUID kind;
	HRESULT status;
	if (!wanted || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (FAILED(status = IMFAttributes_GetGUID(wanted, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &kind)))
		return status;
	if (!same(&kind, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID))
		return same(&kind, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID) ? HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) : E_INVALIDARG;
	if (FAILED(status = find_endpoint(wanted, &device)))
		return status;
	status = open_microphone(device, out);
	IMMDevice_Release(device);
	return status;
}

static HRESULT make_source(IMFAttributes *wanted, IUnknown *with, IUnknown **out) { return MFCreateDeviceSource(wanted, (IMFMediaSource **)out); }
static void shut_source(IUnknown *source) { IMFMediaSource_Shutdown((IMFMediaSource *)source); }

EXPORT HRESULT WINAPI MFCreateDeviceSourceActivate(IMFAttributes *wanted, IMFActivate **out)
{
	static const maker sources = {make_source, shut_source};
	if (!wanted || !out)
		return E_INVALIDARG;
	*out = NULL;
	return make_activate(wanted, &sources, NULL, out);
}

/* ---- finding them ---- */

static HRESULT add_name(IMMDevice *device, IMFAttributes *attributes)
{
	IPropertyStore *properties;
	PROPVARIANT name;
	HRESULT status = IMMDevice_OpenPropertyStore(device, STGM_READ, &properties);
	if (FAILED(status))
		return status;
	PropVariantInit(&name);
	if (SUCCEEDED(status = IPropertyStore_GetValue(properties, &PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR)
		status = IMFAttributes_SetString(attributes, &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, name.pwszVal);
	PropVariantClear(&name);
	IPropertyStore_Release(properties);
	return status;
}

static HRESULT make_activator(IMMDevice *device, IMFActivate **out)
{
	IMFAttributes *attributes;
	WCHAR *id;
	HRESULT status = MFCreateAttributes(&attributes, 3);
	if (FAILED(status))
		return status;
	IMFAttributes_SetGUID(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID);
	if (SUCCEEDED(status = IMMDevice_GetId(device, &id))) {
		IMFAttributes_SetString(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_ENDPOINT_ID, id);
		CoTaskMemFree(id);
		if (SUCCEEDED(status = add_name(device, attributes)))
			status = MFCreateDeviceSourceActivate(attributes, out);
	}
	IMFAttributes_Release(attributes);
	return status;
}

static HRESULT list_endpoints(IMMDeviceCollection *endpoints, IMFActivate ***out, UINT32 *count)
{
	IMFActivate **list;
	UINT total, index;
	HRESULT status = IMMDeviceCollection_GetCount(endpoints, &total);
	if (FAILED(status) || !total)
		return status;
	if (!(list = CoTaskMemAlloc(total * sizeof *list)))
		return E_OUTOFMEMORY;
	for (index = 0; SUCCEEDED(status) && index < total; ++index) {
		IMMDevice *device;
		if (FAILED(status = IMMDeviceCollection_Item(endpoints, index, &device)))
			break;
		if (SUCCEEDED(status = make_activator(device, &list[*count])))
			++*count;
		IMMDevice_Release(device);
	}
	if (SUCCEEDED(status)) {
		*out = list;
		return S_OK;
	}
	for (index = 0; index < *count; ++index)
		IMFActivate_Release(list[index]);
	*count = 0;
	CoTaskMemFree(list);
	return status;
}

EXPORT HRESULT WINAPI MFEnumDeviceSources(IMFAttributes *wanted, IMFActivate ***out, UINT32 *count)
{
	IMMDeviceEnumerator *devices;
	IMMDeviceCollection *endpoints;
	GUID kind;
	HRESULT status;
	if (!wanted || !out || !count)
		return E_INVALIDARG;
	*out = NULL;
	*count = 0;
	if (FAILED(status = IMFAttributes_GetGUID(wanted, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &kind)))
		return status;
	if (same(&kind, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID))
		return S_OK;
	if (!same(&kind, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID))
		return E_INVALIDARG;
	if (FAILED(status = make_enumerator(&devices)))
		return status;
	if (SUCCEEDED(status = IMMDeviceEnumerator_EnumAudioEndpoints(devices, eCapture, DEVICE_STATE_ACTIVE, &endpoints))) {
		status = list_endpoints(endpoints, out, count);
		IMMDeviceCollection_Release(endpoints);
	}
	IMMDeviceEnumerator_Release(devices);
	return status;
}
