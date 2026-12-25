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

static BOOL CALLBACK add_sound(GUID *id, const WCHAR *description, const WCHAR *module, void *context)
{
	static const WCHAR *const known[] = {L"szHardwareID", L"szManufacturerID", L"szProductID", L"szType", L"szRegKey"};
	WCHAR text[64] = L"";
	node *made;
	/* The entry without an identifier stands for whichever device is the default one. */
	if (!id)
		return TRUE;
	made = node_numbered(context);
	StringFromGUID2(id, text, ARRAYSIZE(text));
	put_text(made, L"szDescription", description);
	put_text(made, L"szGuidDeviceID", text);
	put_text(made, L"szDriverName", module);
	put_text(made, L"szDriverPath", module);
	put_missing(made, known, ARRAYSIZE(known));
	put_number(made, L"dwDevnode", 0);
	return TRUE;
}

static void gather_sound(node *self)
{
	const HMODULE library = LoadLibraryW(L"dsound.dll");
	HRESULT (WINAPI *const play)(LPDSENUMCALLBACKW, void *) = (void *)GetProcAddress(library, "DirectSoundEnumerateW");
	HRESULT (WINAPI *const capture)(LPDSENUMCALLBACKW, void *) = (void *)GetProcAddress(library, "DirectSoundCaptureEnumerateW");
	node *const played = node_child(self, L"DxDiag_SoundDevices"), *const recorded = node_child(self, L"DxDiag_SoundCaptureDevices");
	if (play && played)
		play(add_sound, played);
	if (capture && recorded)
		capture(add_sound, recorded);
}

/* ---- files ---- */

static void put_version(node *self, const WCHAR *path)
{
	BYTE block[4096];
	VS_FIXEDFILEINFO *fixed = NULL;
	WCHAR text[64] = L"";
	UINT size = 0;
	if (GetFileVersionInfoSizeW(path, NULL) <= sizeof block && GetFileVersionInfoW(path, 0, sizeof block, block) && VerQueryValueW(block, L"\\", (void **)&fixed, &size) && fixed)
		wsprintfW(text, L"%u.%02u.%04u.%04u", HIWORD(fixed->dwFileVersionMS), LOWORD(fixed->dwFileVersionMS), HIWORD(fixed->dwFileVersionLS), LOWORD(fixed->dwFileVersionLS));
	put_text(self, L"szVersion", text);
}

static void gather_files(node *self)
{
	static const WCHAR *const files[] = {L"d3d8.dll", L"d3d9.dll", L"d3d10.dll", L"d3d11.dll", L"ddraw.dll", L"devenum.dll", L"dinput.dll", L"dinput8.dll", L"dmband.dll",
		L"dmcompos.dll", L"dmime.dll", L"dmloader.dll", L"dmscript.dll", L"dmstyle.dll", L"dmsynth.dll", L"dmusic.dll", L"dplayx.dll", L"dpnet.dll", L"dsound.dll",
		L"dswave.dll", L"dxdiagn.dll", L"dxgi.dll", L"quartz.dll"};
	int index;
	for (index = 0; index < (int)ARRAYSIZE(files); ++index) {
		node *const made = node_numbered(self);
		WIN32_FILE_ATTRIBUTE_DATA found = {0};
		WCHAR path[MAX_PATH];
		GetSystemDirectoryW(path, MAX_PATH - 16);
		lstrcatW(path, L"\\");
		lstrcatW(path, files[index]);
		put_text(made, L"szName", files[index]);
		put_text(made, L"szPath", path);
		put_flag(made, L"bExists", GetFileAttributesExW(path, GetFileExInfoStandard, &found));
		put_version(made, path);
		put_flag(made, L"bBeta", FALSE);
		put_flag(made, L"bDebug", FALSE);
		put_flag(made, L"bObsolete", FALSE);
		put_flag(made, L"bProblem", FALSE);
		put_text(made, L"szAttributes", L"Final Retail");
		put_both(made, L"szLanguageLocalized", L"szLanguageEnglish", L"English");
		put_number(made, L"dwFileTimeLow", found.ftLastWriteTime.dwLowDateTime);
		put_number(made, L"dwFileTimeHigh", found.ftLastWriteTime.dwHighDateTime);
		put_number(made, L"lNumBytes", found.nFileSizeLow);
	}
}

/* ---- filters ---- */

static void put_from_bag(node *made, IPropertyBag *bag, const WCHAR *from, const WCHAR *name)
{
	VARIANT value;
	VariantInit(&value);
	put_text(made, name, SUCCEEDED(IPropertyBag_Read(bag, from, &value, NULL)) && value.vt == VT_BSTR ? value.bstrVal : L"");
	VariantClear(&value);
}

static void gather_category(node *self, ICreateDevEnum *devices, const GUID *category, const WCHAR *title)
{
	IEnumMoniker *all;
	IMoniker *one;
	WCHAR text[64];
	StringFromGUID2(category, text, ARRAYSIZE(text));
	if (ICreateDevEnum_CreateClassEnumerator(devices, category, &all, 0) != S_OK)
		return;
	while (IEnumMoniker_Next(all, 1, &one, NULL) == S_OK) {
		IPropertyBag *bag;
		if (SUCCEEDED(IMoniker_BindToStorage(one, NULL, NULL, &IID_IPropertyBag, (void **)&bag))) {
			node *const made = node_numbered(self);
			put_from_bag(made, bag, L"FriendlyName", L"szName");
			put_from_bag(made, bag, L"CLSID", L"ClsidFilter");
			put_text(made, L"szCatName", title);
			put_text(made, L"ClsidCat", text);
			put_number(made, L"dwInputs", 0);
			put_number(made, L"dwOutputs", 0);
			put_number(made, L"dwMerit", MERIT_NORMAL);
			put_text(made, L"szFileName", L"quartz.dll");
			put_text(made, L"szFileVersion", L"");
			IPropertyBag_Release(bag);
		}
		IMoniker_Release(one);
	}
	IEnumMoniker_Release(all);
}

static void gather_filters(node *self)
{
	ICreateDevEnum *devices;
	if (FAILED(CoCreateInstance(&CLSID_SystemDeviceEnum, NULL, CLSCTX_INPROC_SERVER, &IID_ICreateDevEnum, (void **)&devices)))
		return;
	gather_category(self, devices, &CLSID_LegacyAmFilterCategory, L"DirectShow Filters");
	gather_category(self, devices, &CLSID_AudioRendererCategory, L"Audio Renderers");
	gather_category(self, devices, &CLSID_AudioInputDeviceCategory, L"Audio Capture Sources");
	gather_category(self, devices, &CLSID_VideoInputDeviceCategory, L"Video Capture Sources");
	ICreateDevEnum_Release(devices);
}

/* ---- drives ---- */

static void gather_drives(node *self)
{
	const DWORD drives = GetLogicalDrives();
	int letter;
	for (letter = 0; letter < 26; ++letter) {
		WCHAR path[] = {(WCHAR)('A' + letter), ':', '\\', 0}, name[] = {(WCHAR)('A' + letter), ':', 0}, system[32] = L"", text[64];
		ULARGE_INTEGER left = {.QuadPart = 0}, whole = {.QuadPart = 0};
		node *made;
		if (!(drives >> letter & 1))
			continue;
		made = node_numbered(self);
		GetDiskFreeSpaceExW(path, NULL, &whole, &left);
		GetVolumeInformationW(path, NULL, 0, NULL, NULL, NULL, system, ARRAYSIZE(system));
		put_text(made, L"szDriveLetter", name);
		put_text(made, L"szFileSystem", system);
		wsprintfW(text, L"%lu.%lu GB", (DWORD)(left.QuadPart / MEGABYTE / 1024), (DWORD)(left.QuadPart / MEGABYTE % 1024 * 10 / 1024));
		put_text(made, L"szFreeSpace", text);
		wsprintfW(text, L"%lu.%lu GB", (DWORD)(whole.QuadPart / MEGABYTE / 1024), (DWORD)(whole.QuadPart / MEGABYTE % 1024 * 10 / 1024));
		put_text(made, L"szMaxSpace", text);
		put_number(made, L"dwFreeSpaceLow", left.LowPart);
		put_number(made, L"dwFreeSpaceHigh", left.HighPart);
		put_number(made, L"dwMaxSpaceLow", whole.LowPart);
		put_number(made, L"dwMaxSpaceHigh", whole.HighPart);
		put_text(made, L"szPNPDeviceID", L"");
		put_number(made, L"dwHardDriveIndex", 0);
		put_text(made, L"szModel", L"");
	}
}

/* DirectMusic, DirectInput, DirectPlay and the system's devices have branches of their own without anything told below them. */
static void gather_nothing(node *self) {}

void gather(node *root)
{
	static const struct {
		const WCHAR *name;
		void (*fill)(node *self);
	} branches[] = {{L"DxDiag_SystemInfo", gather_system}, {L"DxDiag_DisplayDevices", gather_displays}, {L"DxDiag_DirectSound", gather_sound},
		{L"DxDiag_DirectMusic", gather_nothing}, {L"DxDiag_DirectInput", gather_nothing}, {L"DxDiag_DirectPlay", gather_nothing},
		{L"DxDiag_SystemDevices", gather_nothing}, {L"DxDiag_DirectXFiles", gather_files}, {L"DxDiag_DirectShowFilters", gather_filters},
		{L"DxDiag_LogicalDisks", gather_drives}};
	int index;
	for (index = 0; index < (int)ARRAYSIZE(branches); ++index) {
		node *const made = node_child(root, branches[index].name);
		if (made)
			branches[index].fill(made);
	}
}
