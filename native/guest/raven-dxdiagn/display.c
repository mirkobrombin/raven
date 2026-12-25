/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven DirectX diagnostics: the graphics adapters, one container for each screen, as DXGI and GDI know them. */
#include "dxdiagn.h"
#include <dxgi.h>

typedef HRESULT (WINAPI *create_factory)(REFIID, void **);

#define MEGABYTE (1024 * 1024)

static void put_identifier(node *self, const WCHAR *name, DWORD value)
{
	WCHAR text[16];
	wsprintfW(text, L"0x%04x", value);
	put_text(self, name, text);
}

static const WCHAR *maker(UINT vendor)
{
	switch (vendor) {
	case 0x10de:
		return L"NVIDIA";
	case 0x1002:
		return L"Advanced Micro Devices, Inc.";
	case 0x8086:
		return L"Intel Corporation";
	default:
		return L"Unknown";
	}
}

static void describe_adapter(node *self, const DXGI_ADAPTER_DESC *adapter, UINT index, const LARGE_INTEGER *driver)
{
	WCHAR text[128];
	/* The memory a program counts on is the adapter's own, or the shared one of an adapter without any. */
	const SIZE_T memory = adapter->DedicatedVideoMemory >= 128 * MEGABYTE ? adapter->DedicatedVideoMemory : adapter->DedicatedVideoMemory + adapter->SharedSystemMemory;
	put_text(self, L"szDescription", adapter->Description);
	put_text(self, L"szManufacturer", maker(adapter->VendorId));
	put_text(self, L"szChipType", adapter->Description);
	put_text(self, L"szDACType", L"Integrated RAMDAC");
	put_identifier(self, L"szVendorId", adapter->VendorId);
	put_identifier(self, L"szDeviceId", adapter->DeviceId);
	wsprintfW(text, L"0x%08x", adapter->SubSysId);
	put_text(self, L"szSubSysId", text);
	put_identifier(self, L"szRevisionId", adapter->Revision);
	wsprintfW(text, L"{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", adapter->VendorId, adapter->DeviceId, adapter->SubSysId & 0xffff, adapter->SubSysId >> 24 & 0xff,
		adapter->SubSysId >> 16 & 0xff, 0, 0, 0, 0, 0, adapter->Revision & 0xff);
	put_text(self, L"szDeviceIdentifier", text);
	wsprintfW(text, L"%lu MB", (DWORD)(memory / MEGABYTE));
	put_both(self, L"szDisplayMemoryLocalized", L"szDisplayMemoryEnglish", text);
	put_number(self, L"iAdapter", index);
	wsprintfW(text, L"%u.%u.%u.%u", HIWORD(driver->HighPart), LOWORD(driver->HighPart), HIWORD(driver->LowPart), LOWORD(driver->LowPart));
	put_text(self, L"szDriverVersion", text);
}

static void describe_screen(node *self, const WCHAR *screen)
{
	DISPLAY_DEVICEW device = {.cb = sizeof device}, monitor = {.cb = sizeof monitor};
	DEVMODEW mode = {.dmSize = sizeof mode};
	WCHAR text[128];
	DWORD index = 0;
	while (EnumDisplayDevicesW(NULL, index, &device, 0) && lstrcmpiW(device.DeviceName, screen))
		++index;
	EnumDisplaySettingsW(screen, ENUM_CURRENT_SETTINGS, &mode);
	EnumDisplayDevicesW(screen, 0, &monitor, 0);
	put_text(self, L"szDeviceName", screen);
	put_text(self, L"szKeyDeviceID", device.DeviceID);
	put_text(self, L"szKeyDeviceKey", device.DeviceKey);
	put_text(self, L"szMonitorName", *monitor.DeviceString ? monitor.DeviceString : L"Generic PnP Monitor");
	wsprintfW(text, L"%lux%lu (32 bit) (%luHz)", mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency);
	put_both(self, L"szDisplayModeLocalized", L"szDisplayModeEnglish", text);
	wsprintfW(text, L"%lu,%lu", mode.dmPelsWidth, mode.dmPelsHeight);
	put_text(self, L"szMonitorMaxRes", text);
	put_number(self, L"dwWidth", mode.dmPelsWidth);
	put_number(self, L"dwHeight", mode.dmPelsHeight);
	put_number(self, L"dwBpp", mode.dmBitsPerPel);
	put_number(self, L"dwRefreshRate", mode.dmDisplayFrequency);
}
