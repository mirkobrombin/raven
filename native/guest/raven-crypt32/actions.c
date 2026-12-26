/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "crypt_private.h"
#include <wintrust.h>

/* The ways of checking whether something is to be trusted: the steps of each, which are functions of libraries that the registry names,
 * the way that belongs to a purpose, and the user's settings for all of them. */

#define TRUST_KEY L"Software\\Microsoft\\Cryptography\\Providers\\Trust\\"
#define SETTINGS_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\WinTrust\\Trust Providers\\Software Publishing"
#define DEFAULT_SETTINGS (WTPF_IGNOREREVOCATIONONTS | WTPF_OFFLINEOK_IND | WTPF_OFFLINEOK_COM | WTPF_OFFLINEOKNBU_IND | WTPF_OFFLINEOKNBU_COM)
#define PATH_ROOM 512

enum { STEP_INITIALIZE, STEP_OBJECT, STEP_SIGNATURE, STEP_CERTIFICATE, STEP_CERTIFICATE_CHECK, STEP_FINAL, STEP_TEST, STEP_CLEANUP, STEP_COUNT };

static const WCHAR *const steps[STEP_COUNT] = {L"Initialization", L"Message", L"Signature", L"Certificate", L"CertCheck", L"FinalPolicy", L"DiagnosticPolicy", L"Cleanup"};

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

static void id_text(WCHAR *text, const GUID *id)
{
	wsprintfW(text, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", id->Data1, id->Data2, id->Data3, id->Data4[0], id->Data4[1], id->Data4[2],
		id->Data4[3], id->Data4[4], id->Data4[5], id->Data4[6], id->Data4[7]);
}

static void step_key(WCHAR *path, int step, const GUID *action)
{
	id_text(path + wsprintfW(path, L"%s%s\\", TRUST_KEY, steps[step]), action);
}

static LSTATUS put_text(HKEY key, const WCHAR *name, const WCHAR *text)
{
	return RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof(WCHAR));
}

/* ---- the steps of an action ---- */

static LSTATUS add_step(int step, const GUID *action, const CRYPT_TRUST_REG_ENTRY *entry)
{
	WCHAR path[PATH_ROOM];
	HKEY key;
	LSTATUS status;
	if (!action || !entry->pwszDLLName || !entry->pwszFunctionName)
		return ERROR_INVALID_PARAMETER;
	step_key(path, step, action);
	if ((status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL)))
		return status;
	if (!(status = put_text(key, L"$DLL", entry->pwszDLLName)))
		status = put_text(key, L"$Function", entry->pwszFunctionName);
	RegCloseKey(key);
	return status;
}

/* Whether a step could not be registered is only told to those who ask for it; the last error says it either way. */
BOOL WINAPI WintrustAddActionID(GUID *action, DWORD flags, CRYPT_REGISTER_ACTIONID *provider)
{
	LSTATUS failure = ERROR_SUCCESS;
	if (!provider || provider->cbStruct < sizeof *provider)
		return refuse(ERROR_INVALID_PARAMETER);
	const CRYPT_TRUST_REG_ENTRY *const entries[STEP_COUNT] = {&provider->sInitProvider, &provider->sObjectProvider, &provider->sSignatureProvider,
		&provider->sCertificateProvider, &provider->sCertificatePolicyProvider, &provider->sFinalPolicyProvider, &provider->sTestPolicyProvider,
		&provider->sCleanupProvider};
	for (int step = 0; step < STEP_COUNT; ++step) {
		const LSTATUS status = add_step(step, action, entries[step]);
		if (status)
			failure = status;
	}
	if (failure)
		SetLastError(failure);
	return !failure || !(flags & WT_ADD_ACTION_ID_RET_RESULT_FLAG);
}

BOOL WINAPI WintrustRemoveActionID(GUID *action)
{
	if (!action) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return TRUE;
	}
	for (int step = 0; step < STEP_COUNT; ++step) {
		WCHAR path[PATH_ROOM];
		step_key(path, step, action);
		RegDeleteKeyW(HKEY_LOCAL_MACHINE, path);
	}
	return TRUE;
}
