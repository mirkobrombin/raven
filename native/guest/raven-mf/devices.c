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
