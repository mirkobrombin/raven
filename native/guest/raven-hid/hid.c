/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven HID component: the calls on open devices, which go to the device as the control codes of the HID class driver. */
#include <windows.h>
#include <winioctl.h>
#include <hidsdi.h>

/* As the driver kit defines them. */
#define HID_CODE(number, method) CTL_CODE(FILE_DEVICE_KEYBOARD, number, method, FILE_ANY_ACCESS)

struct collection_information {
	ULONG descriptor_size;
	BOOLEAN polled;
	UCHAR reserved;
	USHORT vendor, product, version;
};

static BOOLEAN ask(HANDLE device, DWORD code, void *in, DWORD in_size, void *out, DWORD out_size)
{
	/* A device opened for overlapped transfers wants the structure; the answer is there when the call returns. The low bit of the event
	 * keeps the answer from the completion port the program may have for its reads. */
	OVERLAPPED overlapped = {.hEvent = (HANDLE)1};
	DWORD count;
	return DeviceIoControl(device, code, in, in_size, out, out_size, &count, &overlapped) != 0;
}

void NTAPI HidD_GetHidGuid(LPGUID guid)
{
	static const GUID hid = {0x4d1e55b2, 0xf16f, 0x11cf, {0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};
	*guid = hid;
}

BOOLEAN NTAPI HidD_Hello(PCHAR text, ULONG length)
{
	if (length)
		lstrcpynA(text, "Hello\n", length);
	return TRUE;
}

BOOLEAN NTAPI HidD_GetAttributes(HANDLE device, PHIDD_ATTRIBUTES attributes)
{
	struct collection_information information;
	if (!ask(device, HID_CODE(106, METHOD_BUFFERED), NULL, 0, &information, sizeof information))
		return FALSE;
	attributes->Size = sizeof *attributes;
	attributes->VendorID = information.vendor;
	attributes->ProductID = information.product;
	attributes->VersionNumber = information.version;
	return TRUE;
}

BOOLEAN NTAPI HidD_GetPreparsedData(HANDLE device, PHIDP_PREPARSED_DATA *data)
{
	struct collection_information information;
	void *block;
	if (!ask(device, HID_CODE(106, METHOD_BUFFERED), NULL, 0, &information, sizeof information))
		return FALSE;
	block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, information.descriptor_size);
	if (!block) {
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
		return FALSE;
	}
	if (!ask(device, HID_CODE(100, METHOD_NEITHER), NULL, 0, block, information.descriptor_size)) {
		const DWORD error = GetLastError();
		HeapFree(GetProcessHeap(), 0, block);
		SetLastError(error);
		return FALSE;
	}
	*data = block;
	return TRUE;
}

BOOLEAN NTAPI HidD_FreePreparsedData(PHIDP_PREPARSED_DATA data)
{
	return HeapFree(GetProcessHeap(), 0, data) != 0;
}

BOOLEAN NTAPI HidD_FlushQueue(HANDLE device)
{
	return ask(device, HID_CODE(101, METHOD_NEITHER), NULL, 0, NULL, 0);
}

BOOLEAN NTAPI HidD_GetFeature(HANDLE device, PVOID report, ULONG length)
{
	return ask(device, HID_CODE(100, METHOD_OUT_DIRECT), report, length, report, length);
}

BOOLEAN NTAPI HidD_SetFeature(HANDLE device, PVOID report, ULONG length)
{
	return ask(device, HID_CODE(100, METHOD_IN_DIRECT), report, length, NULL, 0);
}

BOOLEAN NTAPI HidD_GetInputReport(HANDLE device, PVOID report, ULONG length)
{
	return ask(device, HID_CODE(104, METHOD_OUT_DIRECT), report, length, report, length);
}

BOOLEAN NTAPI HidD_SetOutputReport(HANDLE device, PVOID report, ULONG length)
{
	return ask(device, HID_CODE(101, METHOD_IN_DIRECT), report, length, NULL, 0);
}

BOOLEAN NTAPI HidD_GetNumInputBuffers(HANDLE device, PULONG count)
{
	return ask(device, HID_CODE(104, METHOD_BUFFERED), NULL, 0, count, sizeof *count);
}

BOOLEAN NTAPI HidD_SetNumInputBuffers(HANDLE device, ULONG count)
{
	return ask(device, HID_CODE(105, METHOD_BUFFERED), &count, sizeof count, NULL, 0);
}

BOOLEAN NTAPI HidD_GetManufacturerString(HANDLE device, PVOID text, ULONG length)
{
	return ask(device, HID_CODE(110, METHOD_OUT_DIRECT), NULL, 0, text, length);
}

BOOLEAN NTAPI HidD_GetProductString(HANDLE device, PVOID text, ULONG length)
{
	return ask(device, HID_CODE(111, METHOD_OUT_DIRECT), NULL, 0, text, length);
}

BOOLEAN NTAPI HidD_GetSerialNumberString(HANDLE device, PVOID text, ULONG length)
{
	return ask(device, HID_CODE(112, METHOD_OUT_DIRECT), NULL, 0, text, length);
}

BOOLEAN NTAPI HidD_GetIndexedString(HANDLE device, ULONG index, PVOID text, ULONG length)
{
	return ask(device, HID_CODE(120, METHOD_OUT_DIRECT), &index, sizeof index, text, length);
}

BOOLEAN NTAPI HidD_GetPhysicalDescriptor(HANDLE device, PVOID descriptor, ULONG length)
{
	return ask(device, HID_CODE(102, METHOD_OUT_DIRECT), NULL, 0, descriptor, length);
}

BOOLEAN NTAPI HidD_GetMsGenreDescriptor(HANDLE device, PVOID descriptor, ULONG length)
{
	return ask(device, HID_CODE(121, METHOD_OUT_DIRECT), NULL, 0, descriptor, length);
}

BOOLEAN NTAPI HidD_GetConfiguration(HANDLE device, PHIDD_CONFIGURATION configuration, ULONG length)
{
	return ask(device, HID_CODE(100, METHOD_BUFFERED), NULL, 0, configuration, length);
}

BOOLEAN NTAPI HidD_SetConfiguration(HANDLE device, PHIDD_CONFIGURATION configuration, ULONG length)
{
	return ask(device, HID_CODE(101, METHOD_BUFFERED), configuration, length, NULL, 0);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	return TRUE;
}
