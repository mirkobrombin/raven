/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven DirectX diagnostics: the system, its sound devices, the files of DirectX, the filters of DirectShow and the drives. */
#include "dxdiagn.h"
#include <dsound.h>
#include <strmif.h>
#include <uuids.h>
#include <winver.h>

#define MEGABYTE (1024 * 1024)

static void put_missing(node *self, const WCHAR *const *names, int count)
{
	while (count--)
		put_text(self, *names++, L"");
}

/* ---- the system ---- */

static void registry_text(const WCHAR *key, const WCHAR *name, WCHAR *out, DWORD letters, const WCHAR *otherwise)
{
	DWORD size = letters * sizeof *out;
	if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, NULL, out, &size) || !*out)
		lstrcpynW(out, otherwise, (int)letters);
}

static void gather_system(node *self)
{
	static const WCHAR windows_key[] = L"Software\\Microsoft\\Windows NT\\CurrentVersion", firmware[] = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
	OSVERSIONINFOW version = {.dwOSVersionInfoSize = sizeof version};
	MEMORYSTATUSEX memory = {.dwLength = sizeof memory};
	SYSTEM_INFO machine;
	SYSTEMTIME now;
	WCHAR text[256], name[128];
	DWORD size = ARRAYSIZE(name), speed = 0, bytes = sizeof speed;
	GetVersionExW(&version);
	GlobalMemoryStatusEx(&memory);
	GetNativeSystemInfo(&machine);
	put_number(self, L"dwOSMajorVersion", version.dwMajorVersion);
	put_number(self, L"dwOSMinorVersion", version.dwMinorVersion);
	put_number(self, L"dwOSBuildNumber", version.dwBuildNumber);
	put_number(self, L"dwOSPlatformID", version.dwPlatformId);
	/* What this function tells of DirectX stopped at 9.0c on every Windows. */
	put_number(self, L"dwDirectXVersionMajor", 9);
	put_number(self, L"dwDirectXVersionMinor", 0);
	put_text(self, L"szDirectXVersionLetter", L"c");
	put_flag(self, L"bDebug", FALSE);
	put_flag(self, L"bIsD3DDebugRuntime", FALSE);
	put_flag(self, L"bNECPC98", FALSE);
	put_large(self, L"ullPhysicalMemory", memory.ullTotalPhys);
	put_large(self, L"ullUsedPageFile", memory.ullTotalPageFile - memory.ullAvailPageFile);
	put_large(self, L"ullAvailPageFile", memory.ullAvailPageFile);
	GetWindowsDirectoryW(text, ARRAYSIZE(text));
	put_text(self, L"szWindowsDir", text);
	put_text(self, L"szCSDVersion", version.szCSDVersion);
	put_text(self, L"szDirectXVersionEnglish", L"4.09.0000.0904");
	put_text(self, L"szDirectXVersionLongEnglish", L"= \"DirectX 9.0c (4.09.0000.0904)");
	put_flag(self, L"bNetMeetingRunning", FALSE);
	GetComputerNameW(name, &size);
	put_both(self, L"szMachineNameLocalized", L"szMachineNameEnglish", name);
	GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SLANGUAGE, text, ARRAYSIZE(text));
	put_text(self, L"szLanguagesLocalized", text);
	GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SENGLANGUAGE, text, ARRAYSIZE(text));
	put_text(self, L"szLanguagesEnglish", text);
	GetLocalTime(&now);
	wsprintfW(text, L"%u/%u/%u, %02u:%02u:%02u", now.wMonth, now.wDay, now.wYear, now.wHour, now.wMinute, now.wSecond);
	put_both(self, L"szTimeLocalized", L"szTimeEnglish", text);
	wsprintfW(text, L"%luMB RAM", (DWORD)(memory.ullTotalPhys / MEGABYTE));
	put_text(self, L"szPhysicalMemoryEnglish", text);
	wsprintfW(text, L"%luMB used, %luMB available", (DWORD)((memory.ullTotalPageFile - memory.ullAvailPageFile) / MEGABYTE), (DWORD)(memory.ullAvailPageFile / MEGABYTE));
	put_both(self, L"szPageFileLocalized", L"szPageFileEnglish", text);
	registry_text(windows_key, L"ProductName", name, ARRAYSIZE(name), L"Windows 10 Pro");
	put_both(self, L"szOSLocalized", L"szOSEnglish", name);
	wsprintfW(text, L"%s %s (%lu.%lu, Build %lu)", name, machine.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL ? L"32-bit" : L"64-bit", version.dwMajorVersion,
		version.dwMinorVersion, version.dwBuildNumber);
	put_both(self, L"szOSExLocalized", L"szOSExEnglish", text);
	put_both(self, L"szOSExLongLocalized", L"szOSExLongEnglish", text);
	registry_text(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", name, ARRAYSIZE(name), L"Processor");
	RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", RRF_RT_REG_DWORD, NULL, &speed, &bytes);
	wsprintfW(text, L"%s (%lu CPUs), ~%lu.%luGHz", name, machine.dwNumberOfProcessors, speed / 1000, speed % 1000 / 100);
	put_text(self, L"szProcessorEnglish", text);
	registry_text(firmware, L"SystemManufacturer", text, ARRAYSIZE(text), L"System manufacturer");
	put_text(self, L"szSystemManufacturerEnglish", text);
	registry_text(firmware, L"SystemProductName", text, ARRAYSIZE(text), L"System Product Name");
	put_text(self, L"szSystemModelEnglish", text);
	registry_text(firmware, L"BIOSVersion", text, ARRAYSIZE(text), L"BIOS");
	put_text(self, L"szBIOSEnglish", text);
	put_text(self, L"szSetupParamEnglish", L"Not present");
	put_text(self, L"szDxDiagVersion", L"10.00.19041.0001 64bit Unicode");
}

/* ---- sound ---- */
