/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* wofutil.dll: files whose content is kept elsewhere, compressed or in the image Windows came from. Files here are always whole. */
#include "absent.h"

#define FAILS(name, words) ANSWER(HRESULT, name, words, HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED))

EXPORT BOOL WINAPI WofShouldCompressBinaries(LPCWSTR volume, PULONG algorithm)
{
	if (algorithm)
		*algorithm = 0;
	return FALSE;
}

EXPORT HRESULT WINAPI WofIsExternalFile(LPCWSTR path, PBOOL external, PULONG provider, PVOID information, PULONG size)
{
	if (!path || !external)
		return E_INVALIDARG;
	*external = FALSE;
	return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES ? HRESULT_FROM_WIN32(GetLastError()) : S_OK;
}

FAILS(WofEnumEntries, 4)
FAILS(WofFileEnumFiles, 4)
FAILS(WofGetDriverVersion, 3)
FAILS(WofSetFileDataLocation, 4)
FAILS(WofWimAddEntry, 5)
FAILS(WofWimEnumFiles, 5)
FAILS(WofWimRemoveEntry, 3)
FAILS(WofWimSuspendEntry, 3)
FAILS(WofWimUpdateEntry, 4)

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
