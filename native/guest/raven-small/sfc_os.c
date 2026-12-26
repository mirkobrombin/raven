/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* sfc_os.dll: which files of the system are protected, and restore points. No file is: the system's own are the runtime's, not the prefix's.
 * A program that asks for a restore point before it installs something is told it has one, as with System Restore turned off on Windows. */
#include "absent.h"
#include <srrestoreptapi.h>

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

ANSWER(BOOL, SfcIsFileProtected, 2, (SetLastError(ERROR_FILE_NOT_FOUND), FALSE))
ANSWER(BOOL, SfcIsKeyProtected, 3, (SetLastError(ERROR_FILE_NOT_FOUND), FALSE))
ANSWER(BOOL, SfcGetNextProtectedFile, 2, (SetLastError(ERROR_NO_MORE_FILES), FALSE))
ANSWER(HANDLE, SfcConnectToServer, 1, nothing(ERROR_NOT_SUPPORTED))
ANSWER(DWORD, SfcClose, 1, ERROR_SUCCESS)
ANSWER(DWORD, SfcFileException, 3, ERROR_SUCCESS)
ANSWER(DWORD, SfcInitProt, 6, ERROR_SUCCESS)
ANSWER(DWORD, SfcInitiateScan, 2, ERROR_SUCCESS)
ANSWER(BOOL, SfcInstallProtectedFiles, 7, TRUE)
ANSWER(void *, SfpInstallCatalog, 3, NULL)
ANSWER(DWORD, SfpDeleteCatalog, 1, ERROR_SUCCESS)
EXPORT BOOL WINAPI SfpVerifyFile(const char *file, char *error, DWORD size) { return TRUE; }

static BOOL restore_point(STATEMGRSTATUS *status)
{
	static volatile LONG64 last;
	if (!status)
		return FALSE;
	status->nStatus = ERROR_SUCCESS;
	status->llSequenceNumber = InterlockedIncrement64(&last);
	return TRUE;
}

EXPORT BOOL WINAPI SRSetRestorePointA(RESTOREPOINTINFOA *point, STATEMGRSTATUS *status) { return restore_point(status); }
EXPORT BOOL WINAPI SRSetRestorePointW(RESTOREPOINTINFOW *point, STATEMGRSTATUS *status) { return restore_point(status); }
