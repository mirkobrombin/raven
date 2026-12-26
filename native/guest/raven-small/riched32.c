/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* riched32.dll: the first rich edit control, whose window class is that of riched20.dll by an older name. */
#include <windows.h>
#include <shlwapi.h>

#define EXPORT __declspec(dllexport)

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	WNDCLASSA class = {.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW | CS_GLOBALCLASS, .cbWndExtra = sizeof(void *), .hInstance = module, .lpszClassName = "RICHEDIT"};
	HMODULE newer;
	switch (reason) {
	case DLL_PROCESS_ATTACH:
		DisableThreadLibraryCalls(module);
		if (!(newer = LoadLibraryW(L"riched20.dll")) || !(class.lpfnWndProc = (WNDPROC)(void *)GetProcAddress(newer, "RichEdit10ANSIWndProc")))
			return FALSE;
		class.hCursor = LoadCursorW(NULL, (WCHAR *)IDC_IBEAM);
		RegisterClassA(&class);
		break;
	case DLL_PROCESS_DETACH:
		if (!reserved)
			UnregisterClassA("RICHEDIT", module);
		break;
	default:
		break;
	}
	return TRUE;
}

EXPORT HRESULT WINAPI DllGetVersion(DLLVERSIONINFO *version)
{
	if (!version || version->cbSize < sizeof *version)
		return E_INVALIDARG;
	version->dwMajorVersion = 5;
	version->dwMinorVersion = 0;
	version->dwBuildNumber = 0;
	version->dwPlatformID = DLLVER_PLATFORM_NT;
	return S_OK;
}
