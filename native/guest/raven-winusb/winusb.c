/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* winusb.dll, for programs that talk to a USB device with no driver of its own. The runtime shows no such devices, so no device a program
 * opened is one, no interface is ever given out and every call on one is refused. What only reads descriptors a program has works. */
#include <windows.h>
#include <winusb.h>

#define EXPORT __declspec(dllexport)

static BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

static BOOL no_interface(void) { return fail(ERROR_INVALID_HANDLE); }

EXPORT BOOL WINAPI WinUsb_Initialize(HANDLE device, PWINUSB_INTERFACE_HANDLE usb)
{
	DWORD flags;

	if (!usb)
		return fail(ERROR_INVALID_PARAMETER);
	*usb = NULL;
	/* A handle to something else does not know the requests of WinUSB. */
	return GetHandleInformation(device, &flags) ? fail(ERROR_INVALID_FUNCTION) : no_interface();
}

EXPORT BOOL WINAPI WinUsb_Free(WINUSB_INTERFACE_HANDLE usb) { return no_interface(); }

EXPORT BOOL WINAPI WinUsb_GetAssociatedInterface(WINUSB_INTERFACE_HANDLE usb, UCHAR index, PWINUSB_INTERFACE_HANDLE other)
{
	return no_interface();
}

EXPORT BOOL WINAPI WinUsb_GetDescriptor(WINUSB_INTERFACE_HANDLE usb, UCHAR kind, UCHAR index, USHORT language, PUCHAR data, ULONG room, PULONG size)
{
	return no_interface();
}

EXPORT BOOL WINAPI WinUsb_QueryInterfaceSettings(WINUSB_INTERFACE_HANDLE usb, UCHAR alternate, PUSB_INTERFACE_DESCRIPTOR descriptor)
{
	return no_interface();
}

EXPORT BOOL WINAPI WinUsb_QueryDeviceInformation(WINUSB_INTERFACE_HANDLE usb, ULONG kind, PULONG size, PVOID data) { return no_interface(); }
EXPORT BOOL WINAPI WinUsb_SetCurrentAlternateSetting(WINUSB_INTERFACE_HANDLE usb, UCHAR setting) { return no_interface(); }
EXPORT BOOL WINAPI WinUsb_GetCurrentAlternateSetting(WINUSB_INTERFACE_HANDLE usb, PUCHAR setting) { return no_interface(); }

EXPORT BOOL WINAPI WinUsb_QueryPipe(WINUSB_INTERFACE_HANDLE usb, UCHAR alternate, UCHAR index, PWINUSB_PIPE_INFORMATION pipe)
{
	return no_interface();
}

EXPORT BOOL WINAPI WinUsb_QueryPipeEx(WINUSB_INTERFACE_HANDLE usb, UCHAR alternate, UCHAR index, PWINUSB_PIPE_INFORMATION_EX pipe)
{
	return no_interface();
}

EXPORT BOOL WINAPI WinUsb_SetPipePolicy(WINUSB_INTERFACE_HANDLE usb, UCHAR pipe, ULONG policy, ULONG size, PVOID value) { return no_interface(); }
EXPORT BOOL WINAPI WinUsb_GetPipePolicy(WINUSB_INTERFACE_HANDLE usb, UCHAR pipe, ULONG policy, PULONG size, PVOID value) { return no_interface(); }
EXPORT BOOL WINAPI WinUsb_SetPowerPolicy(WINUSB_INTERFACE_HANDLE usb, ULONG policy, ULONG size, PVOID value) { return no_interface(); }
EXPORT BOOL WINAPI WinUsb_GetPowerPolicy(WINUSB_INTERFACE_HANDLE usb, ULONG policy, PULONG size, PVOID value) { return no_interface(); }

EXPORT BOOL WINAPI WinUsb_ReadPipe(WINUSB_INTERFACE_HANDLE usb, UCHAR pipe, PUCHAR data, ULONG room, PULONG size, LPOVERLAPPED overlapped)
{
	return no_interface();
}

EXPORT BOOL WINAPI WinUsb_WritePipe(WINUSB_INTERFACE_HANDLE usb, UCHAR pipe, PUCHAR data, ULONG size, PULONG written, LPOVERLAPPED overlapped)
{
	return no_interface();
}

EXPORT BOOL WINAPI WinUsb_ControlTransfer(WINUSB_INTERFACE_HANDLE usb, WINUSB_SETUP_PACKET setup, PUCHAR data, ULONG size, PULONG moved, LPOVERLAPPED overlapped)
{
	return no_interface();
}

EXPORT BOOL WINAPI WinUsb_ResetPipe(WINUSB_INTERFACE_HANDLE usb, UCHAR pipe) { return no_interface(); }
EXPORT BOOL WINAPI WinUsb_AbortPipe(WINUSB_INTERFACE_HANDLE usb, UCHAR pipe) { return no_interface(); }
EXPORT BOOL WINAPI WinUsb_FlushPipe(WINUSB_INTERFACE_HANDLE usb, UCHAR pipe) { return no_interface(); }

EXPORT BOOL WINAPI WinUsb_GetOverlappedResult(WINUSB_INTERFACE_HANDLE usb, LPOVERLAPPED overlapped, LPDWORD size, BOOL wait)
{
	return no_interface();
}

/* The next descriptor of a kind in a list of them, each of which begins with its length. */
EXPORT PUSB_COMMON_DESCRIPTOR WINAPI WinUsb_ParseDescriptors(PVOID buffer, ULONG total, PVOID start, LONG kind)
{
	const BYTE *const end = (const BYTE *)buffer + total;
	BYTE *at = start;

	if (at < (BYTE *)buffer)
		return NULL;
	while (at < end && (size_t)(end - at) >= sizeof(USB_COMMON_DESCRIPTOR)) {
		const PUSB_COMMON_DESCRIPTOR descriptor = (PUSB_COMMON_DESCRIPTOR)at;

		if (descriptor->bLength < sizeof *descriptor || descriptor->bLength > end - at)
			return NULL;
		if (descriptor->bDescriptorType == kind)
			return descriptor;
		at += descriptor->bLength;
	}
	return NULL;
}

/* The next interface of a configuration with the numbers asked for, -1 being any. */
EXPORT PUSB_INTERFACE_DESCRIPTOR WINAPI WinUsb_ParseConfigurationDescriptor(PUSB_CONFIGURATION_DESCRIPTOR configuration, PVOID start, LONG number,
	LONG alternate, LONG class, LONG subclass, LONG protocol)
{
	BYTE *at = start;
	PUSB_INTERFACE_DESCRIPTOR found;

	while ((found = (PUSB_INTERFACE_DESCRIPTOR)WinUsb_ParseDescriptors(configuration, configuration->wTotalLength, at, USB_INTERFACE_DESCRIPTOR_TYPE))) {
		if (found->bLength >= sizeof *found && (number == -1 || found->bInterfaceNumber == number) &&
			(alternate == -1 || found->bAlternateSetting == alternate) && (class == -1 || found->bInterfaceClass == class) &&
			(subclass == -1 || found->bInterfaceSubClass == subclass) && (protocol == -1 || found->bInterfaceProtocol == protocol))
			return found;
		at = (BYTE *)found + found->bLength;
	}
	return NULL;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	return TRUE;
}
