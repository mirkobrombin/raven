/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the system's libraries tell of their version when a setup asks them, and whether they can be unloaded. */
#include <windows.h>
#include <shlwapi.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "library_versions_answers.inc"
#endif

typedef HRESULT (WINAPI *version_of)(void *);
typedef HRESULT (WINAPI *unloadable)(void);

static void ask(const char *name, version_of version, DWORD size)
{
	DLLVERSIONINFO2 told;
	memset(&told, 0x55, sizeof told);
	told.info1.cbSize = size;
	const HRESULT result = version(&told);
	note("%s size %ld %08lx %ld", name, size, result, told.info1.cbSize);
	/* The builds are the system's own. */
	note(" version %ld.%ld", told.info1.dwMajorVersion, told.info1.dwMinorVersion);
	note(" build %s platform %ld", told.info1.dwBuildNumber == 0x55555555 ? "kept" : told.info1.dwBuildNumber ? "some" : "none", told.info1.dwPlatformID);
	const DWORD high = (DWORD)(told.ullVersion >> 32), low = (DWORD)told.ullVersion;
	note(" flags %lx", told.dwFlags);
	note(" whole %d", HIWORD(high));
	note(".%d", LOWORD(high));
	note(" %s", low == 0x55555555 ? "kept" : HIWORD(low) == told.info1.dwBuildNumber ? "same build" : "another build");
	note("\n");
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	static const char *const libraries[] = {"shell32", "shlwapi", "comctl32", "explorerframe", "browseui", "shdocvw", "ieframe", "mshtml", "urlmon", "wininet", "msi", "webcheck",
		"inetcomm", "winmm", "comdlg32", "ole32", "oleaut32", "propsys", "uxtheme", "msxml3", "msxml6", "itss", "hhctrl.ocx", "mlang", "shdoclc", "browselc", "jscript",
		"vbscript", "scrrun", "wshom.ocx", "imgutil", "iernonce", "actxprxy", "atl", "riched20", "zipfldr", "cryptui", "wintrust", "sensapi", "inseng", "occache", "mstask", "linkinfo",
		"ntshrui", "wuapi", "wuaueng", "qmgrprxy", "comcat", "msident", "sendmail", "dxgi", "timedate.cpl", "main.cpl", "appwiz.cpl", "inetcpl.cpl"};
	for (int at = 0; at < (int)ARRAYSIZE(libraries); ++at) {
		const HMODULE module = LoadLibraryA(libraries[at]);
		const version_of version = module ? (version_of)GetProcAddress(module, "DllGetVersion") : NULL;
		const unloadable free_now = module ? (unloadable)GetProcAddress(module, "DllCanUnloadNow") : NULL;
		const HRESULT now = free_now ? free_now() : 0x77;
		note("%s loaded %d version %d unload %lx\n", libraries[at], module != NULL, version != NULL, now);
		if (!version)
			continue;
		ask(libraries[at], version, sizeof(DLLVERSIONINFO));
		ask(libraries[at], version, sizeof(DLLVERSIONINFO2));
		ask(libraries[at], version, 12);
		ask(libraries[at], version, 0);
	}
	measured_end();
}
