/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* bluetoothapis.dll and bthprops.cpl, the older library with the same functions. Programs see a computer without a Bluetooth radio: there
 * is no radio and no device to find, and no handle of one is valid. The service records a program has are read as anywhere. */
#define BluetoothSdpGetElementData undecorated_get_element_data
#define BluetoothSdpGetString undecorated_get_string
#include <winsock2.h>
#include <windows.h>
#include <bthsdpdef.h>
#include <bluetoothapis.h>
#undef BluetoothSdpGetElementData
#undef BluetoothSdpGetString

#define EXPORT __declspec(dllexport)

static BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* ---- radios and devices ---- */

EXPORT HBLUETOOTH_RADIO_FIND WINAPI BluetoothFindFirstRadio(const BLUETOOTH_FIND_RADIO_PARAMS *how, HANDLE *radio)
{
	if (!how || !radio)
		SetLastError(ERROR_INVALID_PARAMETER);
	else
		SetLastError(how->dwSize == sizeof *how ? ERROR_NO_MORE_ITEMS : ERROR_REVISION_MISMATCH);
	return NULL;
}

EXPORT BOOL WINAPI BluetoothFindNextRadio(HBLUETOOTH_RADIO_FIND find, HANDLE *radio) { return fail(ERROR_INVALID_HANDLE); }
EXPORT BOOL WINAPI BluetoothFindRadioClose(HBLUETOOTH_RADIO_FIND find) { return fail(ERROR_INVALID_HANDLE); }

EXPORT DWORD WINAPI BluetoothGetRadioInfo(HANDLE radio, PBLUETOOTH_RADIO_INFO info)
{
	if (!info)
		return ERROR_INVALID_PARAMETER;
	return info->dwSize == sizeof *info ? ERROR_INVALID_HANDLE : ERROR_REVISION_MISMATCH;
}

EXPORT HBLUETOOTH_DEVICE_FIND WINAPI BluetoothFindFirstDevice(const BLUETOOTH_DEVICE_SEARCH_PARAMS *how, BLUETOOTH_DEVICE_INFO *device)
{
	if (!how || !device)
		SetLastError(ERROR_INVALID_PARAMETER);
	else if (how->dwSize != sizeof *how || device->dwSize != sizeof *device)
		SetLastError(ERROR_REVISION_MISMATCH);
	else
		SetLastError(how->hRadio ? ERROR_INVALID_HANDLE : ERROR_NO_MORE_ITEMS);
	return NULL;
}

EXPORT BOOL WINAPI BluetoothFindNextDevice(HBLUETOOTH_DEVICE_FIND find, BLUETOOTH_DEVICE_INFO *device) { return fail(ERROR_INVALID_HANDLE); }
EXPORT BOOL WINAPI BluetoothFindDeviceClose(HBLUETOOTH_DEVICE_FIND find) { return fail(ERROR_INVALID_HANDLE); }

/* What a call about a device comes to: the radio it names is none, and without one there is nowhere to look for the device. */
static DWORD no_device(HANDLE radio, const BLUETOOTH_DEVICE_INFO *device)
{
	if (!device)
		return ERROR_INVALID_PARAMETER;
	if (device->dwSize != sizeof *device)
		return ERROR_REVISION_MISMATCH;
	return radio ? ERROR_INVALID_HANDLE : ERROR_NOT_FOUND;
}

EXPORT DWORD WINAPI BluetoothGetDeviceInfo(HANDLE radio, BLUETOOTH_DEVICE_INFO *device) { return no_device(radio, device); }
EXPORT DWORD WINAPI BluetoothUpdateDeviceRecord(const BLUETOOTH_DEVICE_INFO *device) { return no_device(NULL, device); }
EXPORT DWORD WINAPI BluetoothRemoveDevice(const BLUETOOTH_ADDRESS *address) { return address ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER; }

EXPORT DWORD WINAPI BluetoothEnumerateInstalledServices(HANDLE radio, const BLUETOOTH_DEVICE_INFO *device, DWORD *count, GUID *services)
{
	if (!count)
		return ERROR_INVALID_PARAMETER;
	*count = 0;
	return no_device(radio, device);
}

EXPORT DWORD WINAPI BluetoothSetServiceState(HANDLE radio, const BLUETOOTH_DEVICE_INFO *device, const GUID *service, DWORD flags)
{
	return service ? no_device(radio, device) : ERROR_INVALID_PARAMETER;
}

EXPORT DWORD WINAPI BluetoothSetLocalServiceInfo(HANDLE radio, const GUID *class, ULONG instance, const BLUETOOTH_LOCAL_SERVICE_INFO *info)
{
	return class && info ? radio ? ERROR_INVALID_HANDLE : ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT BOOL WINAPI BluetoothIsConnectable(HANDLE radio) { return FALSE; }
EXPORT BOOL WINAPI BluetoothIsDiscoverable(HANDLE radio) { return FALSE; }
EXPORT BOOL WINAPI BluetoothEnableDiscovery(HANDLE radio, BOOL enabled) { return FALSE; }
EXPORT BOOL WINAPI BluetoothEnableIncomingConnections(HANDLE radio, BOOL enabled) { return FALSE; }

/* The functions are those of version 2.1. */
EXPORT BOOL WINAPI BluetoothIsVersionAvailable(UCHAR major, UCHAR minor)
{
	return major < 2 || (major == 2 && minor <= 1);
}

/* ---- pairing ---- */

EXPORT DWORD WINAPI BluetoothAuthenticateDevice(HWND parent, HANDLE radio, BLUETOOTH_DEVICE_INFO *device, PWSTR passkey, ULONG length)
{
	return no_device(radio, device);
}

EXPORT DWORD WINAPI BluetoothAuthenticateDeviceEx(HWND parent, HANDLE radio, BLUETOOTH_DEVICE_INFO *device, PBLUETOOTH_OOB_DATA_INFO data,
	AUTHENTICATION_REQUIREMENTS requirements)
{
	return no_device(radio, device);
}

EXPORT DWORD WINAPI BluetoothAuthenticateMultipleDevices(HWND parent, HANDLE radio, DWORD count, BLUETOOTH_DEVICE_INFO *devices)
{
	return count ? no_device(radio, devices) : ERROR_INVALID_PARAMETER;
}

EXPORT DWORD WINAPI BluetoothSendAuthenticationResponse(HANDLE radio, const BLUETOOTH_DEVICE_INFO *device, LPWSTR passkey)
{
	return no_device(radio, device);
}

EXPORT DWORD WINAPI BluetoothSendAuthenticationResponseEx(HANDLE radio, PBLUETOOTH_AUTHENTICATE_RESPONSE response)
{
	return response ? radio ? ERROR_INVALID_HANDLE : ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

/* A program may ask to be told of devices that want to pair before there is a radio. None ever does. */
static DWORD register_callback(HBLUETOOTH_AUTHENTICATION_REGISTRATION *registration, BOOL callback)
{
	if (!registration || !callback)
		return ERROR_INVALID_PARAMETER;
	*registration = HeapAlloc(GetProcessHeap(), 0, 1);
	return *registration ? ERROR_SUCCESS : ERROR_OUTOFMEMORY;
}

EXPORT DWORD WINAPI BluetoothRegisterForAuthentication(const BLUETOOTH_DEVICE_INFO *device, HBLUETOOTH_AUTHENTICATION_REGISTRATION *registration,
	PFN_AUTHENTICATION_CALLBACK callback, PVOID argument)
{
	return register_callback(registration, callback != NULL);
}

EXPORT DWORD WINAPI BluetoothRegisterForAuthenticationEx(const BLUETOOTH_DEVICE_INFO *device, HBLUETOOTH_AUTHENTICATION_REGISTRATION *registration,
	PFN_AUTHENTICATION_CALLBACK_EX callback, PVOID argument)
{
	return register_callback(registration, callback != NULL);
}

EXPORT BOOL WINAPI BluetoothUnregisterAuthentication(HBLUETOOTH_AUTHENTICATION_REGISTRATION registration)
{
	return registration ? HeapFree(GetProcessHeap(), 0, registration) : fail(ERROR_INVALID_HANDLE);
}

/* ---- windows ---- */

/* With no radio the window that lets the user choose a device has nothing to show, and closes as if the user gave up. */
EXPORT BOOL WINAPI BluetoothSelectDevices(BLUETOOTH_SELECT_DEVICE_PARAMS *how)
{
	if (!how)
		return fail(ERROR_INVALID_PARAMETER);
	if (how->dwSize != sizeof *how)
		return fail(ERROR_REVISION_MISMATCH);
	how->cNumDevices = 0;
	how->pDevices = NULL;
	return fail(ERROR_CANCELLED);
}

EXPORT BOOL WINAPI BluetoothSelectDevicesFree(BLUETOOTH_SELECT_DEVICE_PARAMS *how) { return how != NULL; }
EXPORT BOOL WINAPI BluetoothDisplayDeviceProperties(HWND parent, BLUETOOTH_DEVICE_INFO *device) { return fail(no_device(NULL, device)); }

/* ---- service records ---- */
