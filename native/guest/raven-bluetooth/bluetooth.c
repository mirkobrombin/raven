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

/* An element of a record: a byte with its type and how its size is told, the size, and the content, most significant byte first. */
static BOOL split_element(const BYTE *stream, ULONG room, ULONG *head, ULONG *size)
{
	const BYTE index = room ? stream[0] & 7 : 0;
	ULONG at;

	if (!room)
		return FALSE;
	*head = 1;
	if (index < 5) {
		*size = stream[0] >> 3 == SDP_TYPE_NIL ? 0 : 1u << index;
	} else {
		*head += 1u << (index - 5);
		if (room < *head)
			return FALSE;
		for (*size = 0, at = 1; at < *head; ++at)
			*size = *size << 8 | stream[at];
	}
	return *size <= room - *head;
}

static ULONGLONG read_number(const BYTE *data, ULONG size)
{
	ULONGLONG value = 0;

	while (size--)
		value = value << 8 | *data++;
	return value;
}

static void read_guid(const BYTE *data, GUID *out)
{
	int index;

	out->Data1 = (ULONG)read_number(data, 4);
	out->Data2 = (USHORT)read_number(data + 4, 2);
	out->Data3 = (USHORT)read_number(data + 6, 2);
	for (index = 0; index < 8; ++index)
		out->Data4[index] = data[8 + index];
}

/* An integer of 1, 2, 4, 8 or 16 bytes, in the member of its own size. */
static DWORD read_integer(const BYTE *data, ULONG size, BOOL is_signed, PSDP_ELEMENT_DATA out)
{
	ULONG power = 0;

	while (1u << power < size)
		++power;
	if (1u << power != size || power > 4)
		return ERROR_INVALID_PARAMETER;
	out->specificType = (SDP_SPECIFICTYPE)(power << 8 | (is_signed ? SDP_ST_INT8 : SDP_ST_UINT8));
	switch (size) {
	case 1: out->data.uint8 = data[0]; break;
	case 2: out->data.uint16 = (USHORT)read_number(data, 2); break;
	case 4: out->data.uint32 = (ULONG)read_number(data, 4); break;
	case 8: out->data.uint64 = read_number(data, 8); break;
	default:
		out->data.uint128.HighPart = read_number(data, 8);
		out->data.uint128.LowPart = read_number(data + 8, 8);
	}
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI BluetoothSdpGetElementData(LPBYTE stream, ULONG room, PSDP_ELEMENT_DATA out)
{
	ULONG head, size;
	BYTE *content;

	if (!stream || !out || !split_element(stream, room, &head, &size))
		return ERROR_INVALID_PARAMETER;
	content = stream + head;
	out->type = (SDP_TYPE)(stream[0] >> 3);
	out->specificType = SDP_ST_NONE;
	switch (out->type) {
	case SDP_TYPE_NIL:
		return ERROR_SUCCESS;
	case SDP_TYPE_UINT:
	case SDP_TYPE_INT:
		return read_integer(content, size, out->type == SDP_TYPE_INT, out);
	case SDP_TYPE_BOOLEAN:
		out->data.booleanVal = size ? content[0] : 0;
		return size == 1 ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
	case SDP_TYPE_UUID:
		if (size == 2) {
			out->specificType = SDP_ST_UUID16;
			out->data.uuid16 = (USHORT)read_number(content, 2);
		} else if (size == 4) {
			out->specificType = SDP_ST_UUID32;
			out->data.uuid32 = (ULONG)read_number(content, 4);
		} else if (size == 16) {
			out->specificType = SDP_ST_UUID128;
			read_guid(content, &out->data.uuid128);
		} else {
			return ERROR_INVALID_PARAMETER;
		}
		return ERROR_SUCCESS;
	case SDP_TYPE_STRING:
	case SDP_TYPE_URL:
		out->data.string.value = content;
		out->data.string.length = size;
		return ERROR_SUCCESS;
	case SDP_TYPE_SEQUENCE:
	case SDP_TYPE_ALTERNATIVE:
		/* A list is handed out whole, as the functions that walk through it take it. */
		out->data.sequence.value = stream;
		out->data.sequence.length = head + size;
		return ERROR_SUCCESS;
	default:
		return ERROR_INVALID_PARAMETER;
	}
}

/* The content of a list. */
static BOOL open_list(const BYTE *stream, ULONG room, const BYTE **at, const BYTE **end)
{
	ULONG head, size;

	if (!stream || !split_element(stream, room, &head, &size) || (stream[0] >> 3 != SDP_TYPE_SEQUENCE && stream[0] >> 3 != SDP_TYPE_ALTERNATIVE))
		return FALSE;
	*at = stream + head;
	*end = *at + size;
	return TRUE;
}

EXPORT DWORD WINAPI BluetoothSdpGetContainerElementData(LPBYTE stream, ULONG room, HBLUETOOTH_CONTAINER_ELEMENT *place, PSDP_ELEMENT_DATA out)
{
	const BYTE *at, *end;
	ULONG head, size;
	DWORD status;

	if (!place || !out || !open_list(stream, room, &at, &end))
		return ERROR_INVALID_PARAMETER;
	if (*place)
		at = *place;
	if (at < stream || at > end)
		return ERROR_INVALID_PARAMETER;
	if (at == end)
		return ERROR_NO_MORE_ITEMS;
	if (!split_element(at, (ULONG)(end - at), &head, &size))
		return ERROR_INVALID_PARAMETER;
	status = BluetoothSdpGetElementData((BYTE *)at, head + size, out);
	*place = (BYTE *)at + head + size;
	return status;
}

/* A record is a list of attributes: a number of two bytes and the value that goes with it. */
EXPORT BOOL WINAPI BluetoothSdpEnumAttributes(LPBYTE stream, ULONG room, PFN_BLUETOOTH_ENUM_ATTRIBUTES_CALLBACK tell, LPVOID argument)
{
	const BYTE *at, *end;
	ULONG head, size;

	if (!tell || !open_list(stream, room, &at, &end))
		return fail(ERROR_INVALID_PARAMETER);
	while (at < end) {
		if (!split_element(at, (ULONG)(end - at), &head, &size) || at[0] >> 3 != SDP_TYPE_UINT || size != 2)
			return fail(ERROR_INVALID_PARAMETER);
		const ULONG number = (ULONG)read_number(at + head, 2);
		at += head + size;
		if (!split_element(at, (ULONG)(end - at), &head, &size))
			return fail(ERROR_INVALID_PARAMETER);
		if (!tell(number, (BYTE *)at, head + size, argument))
			break;
		at += head + size;
	}
	return TRUE;
}

struct wanted_attribute {
	ULONG number, size;
	BYTE *value;
};

static BOOL CALLBACK find_attribute(ULONG number, LPBYTE value, ULONG size, LPVOID argument)
{
	struct wanted_attribute *wanted = argument;

	if (number != wanted->number)
		return TRUE;
	wanted->value = value;
	wanted->size = size;
	return FALSE;
}

EXPORT DWORD WINAPI BluetoothSdpGetAttributeValue(LPBYTE record, ULONG size, USHORT number, PSDP_ELEMENT_DATA out)
{
	struct wanted_attribute wanted = {number, 0, NULL};

	if (!out || !BluetoothSdpEnumAttributes(record, size, find_attribute, &wanted))
		return ERROR_INVALID_PARAMETER;
	return wanted.value ? BluetoothSdpGetElementData(wanted.value, wanted.size, out) : ERROR_FILE_NOT_FOUND;
}

/* A text of a record. The record lists its languages, each with the encoding of its texts and the number its attributes start at; without a
 * choice of the caller the first language counts, or UTF-8 at the usual number. */
EXPORT DWORD WINAPI BluetoothSdpGetString(LPBYTE record, ULONG size, const PSDP_STRING_TYPE_DATA how, USHORT offset, PWCHAR text, PULONG length)
{
	enum { LANGUAGE_LIST = 6, USUAL_START = 0x100, MIB_UTF8 = 106, MIB_LATIN1 = 4, MIB_UTF16 = 1015 };
	USHORT start = USUAL_START, encoding = MIB_UTF8;
	SDP_ELEMENT_DATA value, part;
	HBLUETOOTH_CONTAINER_ELEMENT place = NULL;
	ULONG needed, index;
	DWORD status;

	if (!length)
		return ERROR_INVALID_PARAMETER;
	if (how) {
		start = how->attributeID;
		encoding = how->mibeNum;
	} else if (!BluetoothSdpGetAttributeValue(record, size, LANGUAGE_LIST, &value) && value.type == SDP_TYPE_SEQUENCE) {
		USHORT numbers[3];

		for (index = 0; index < 3 && !BluetoothSdpGetContainerElementData(value.data.sequence.value, value.data.sequence.length, &place, &part) &&
			part.specificType == SDP_ST_UINT16; ++index)
			numbers[index] = part.data.uint16;
		if (index == 3) {
			encoding = numbers[1];
			start = numbers[2];
		}
	}
	status = BluetoothSdpGetAttributeValue(record, size, (USHORT)(start + offset), &value);
	if (status)
		return status;
	if (value.type != SDP_TYPE_STRING)
		return ERROR_INVALID_PARAMETER;
	while (value.data.string.length && encoding != MIB_UTF16 && !value.data.string.value[value.data.string.length - 1])
		--value.data.string.length;
	if (encoding == MIB_UTF16)
		needed = value.data.string.length / 2;
	else
		needed = value.data.string.length ? (ULONG)MultiByteToWideChar(encoding == MIB_LATIN1 ? 28591 : CP_UTF8, 0, (LPCSTR)value.data.string.value,
			(int)value.data.string.length, NULL, 0) : 0;
	if (!text || *length < needed + 1) {
		*length = needed + 1;
		return ERROR_MORE_DATA;
	}
	if (encoding == MIB_UTF16)
		for (index = 0; index < needed; ++index)
			text[index] = (WCHAR)read_number(value.data.string.value + 2 * index, 2);
	else if (needed)
		MultiByteToWideChar(encoding == MIB_LATIN1 ? 28591 : CP_UTF8, 0, (LPCSTR)value.data.string.value, (int)value.data.string.length, text, (int)needed);
	text[needed] = 0;
	*length = needed + 1;
	return ERROR_SUCCESS;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	return TRUE;
}
