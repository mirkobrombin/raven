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
