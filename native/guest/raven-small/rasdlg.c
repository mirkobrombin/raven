/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* rasdlg.dll: the dialogs for dial-up connections, of which there are none: each closes at once and says why. */
#include <windows.h>
#include <ras.h>
#include <raserror.h>
#include <rasdlg.h>

#define EXPORT __declspec(dllexport)
#define REFUSE(info) \
	if (!info) \
		return FALSE; \
	info->dwError = ERROR_CANNOT_FIND_PHONEBOOK_ENTRY; \
	return FALSE

EXPORT WINBOOL WINAPI RasPhonebookDlgA(LPSTR book, LPSTR entry, LPRASPBDLGA info) { REFUSE(info); }
EXPORT WINBOOL WINAPI RasPhonebookDlgW(LPWSTR book, LPWSTR entry, LPRASPBDLGW info) { REFUSE(info); }
EXPORT WINBOOL WINAPI RasEntryDlgA(LPSTR book, LPSTR entry, LPRASENTRYDLGA info) { REFUSE(info); }
EXPORT WINBOOL WINAPI RasEntryDlgW(LPWSTR book, LPWSTR entry, LPRASENTRYDLGW info) { REFUSE(info); }
EXPORT WINBOOL WINAPI RasDialDlgA(LPSTR book, LPSTR entry, LPSTR number, LPRASDIALDLG info) { REFUSE(info); }
EXPORT WINBOOL WINAPI RasDialDlgW(LPWSTR book, LPWSTR entry, LPWSTR number, LPRASDIALDLG info) { REFUSE(info); }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
