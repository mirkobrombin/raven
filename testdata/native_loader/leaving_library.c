/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A library that tells when it hears that its process ends, and whether the process as a whole ends or only the library leaves it. */
#include <windows.h>

__declspec(dllexport) int library_number = LIBRARY;

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void *reserved)
{
	char text[64];
	DWORD done;
	(void)self;
	if (reason == DLL_PROCESS_ATTACH || reason == DLL_PROCESS_DETACH)
		WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, wsprintfA(text, "library %d %s %d\n", LIBRARY, reason ? "starts" : "leaves", reserved != NULL), &done, NULL);
	return TRUE;
}
