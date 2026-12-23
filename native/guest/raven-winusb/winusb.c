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
