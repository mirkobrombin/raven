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

static FARPROC function_named(const WCHAR *path, const WCHAR *function)
{
	WCHAR library[MAX_PATH], wide[256];
	char name[256];
	DWORD library_size = sizeof library, name_size = sizeof wide;
	HMODULE module;
	if (RegGetValueW(HKEY_LOCAL_MACHINE, path, L"$DLL", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, library, &library_size) ||
		RegGetValueW(HKEY_LOCAL_MACHINE, path, function, RRF_RT_REG_SZ, NULL, wide, &name_size) ||
		!WideCharToMultiByte(CP_ACP, 0, wide, -1, name, sizeof name, NULL, NULL))
		return NULL;
	if (!(module = GetModuleHandleW(library)))
		module = LoadLibraryW(library);
	return module ? GetProcAddress(module, name) : NULL;
}

/* ---- what the steps build their findings with ---- */

static void *give(DWORD size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

static void take_back(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

/* One more place at the end of a list; NULL when there is no memory for it. */
static void *longer(void **list, DWORD count, DWORD each)
{
	void *const made = *list ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, *list, (SIZE_T)(count + 1) * each) : give(each);
	if (!made) {
		SetLastError(ERROR_OUTOFMEMORY);
		return NULL;
	}
	*list = made;
	return (BYTE *)made + (SIZE_T)count * each;
}

static BOOL add_store(CRYPT_PROVIDER_DATA *data, HCERTSTORE store)
{
	HCERTSTORE *const place = longer((void **)&data->pahStores, data->chStores, sizeof *place);
	if (!place)
		return FALSE;
	*place = CertDuplicateStore(store);
	++data->chStores;
	return TRUE;
}

static BOOL add_signer(CRYPT_PROVIDER_DATA *data, BOOL counter, DWORD index, CRYPT_PROVIDER_SGNR *signer)
{
	CRYPT_PROVIDER_SGNR *place;
	if (signer->cbStruct > sizeof *signer || (counter && index >= data->csSigners))
		return refuse(ERROR_INVALID_PARAMETER);
	CRYPT_PROVIDER_SGNR **const list = counter ? &data->pasSigners[index].pasCounterSigners : &data->pasSigners;
	DWORD *const count = counter ? &data->pasSigners[index].csCounterSigners : &data->csSigners;
	if (!(place = longer((void **)list, *count, sizeof *place)))
		return FALSE;
	CopyMemory(place, signer, signer->cbStruct);
	++*count;
	return TRUE;
}

static BOOL add_certificate(CRYPT_PROVIDER_DATA *data, DWORD index, BOOL counter, DWORD counter_index, PCCERT_CONTEXT certificate)
{
	CRYPT_PROVIDER_CERT *place;
	if (index >= data->csSigners || (counter && counter_index >= data->pasSigners[index].csCounterSigners))
		return refuse(ERROR_INVALID_PARAMETER);
	CRYPT_PROVIDER_SGNR *const signer = counter ? &data->pasSigners[index].pasCounterSigners[counter_index] : &data->pasSigners[index];
	if (!(place = longer((void **)&signer->pasCertChain, signer->csCertChain, sizeof *place)))
		return FALSE;
	place->cbStruct = sizeof *place;
	place->pCert = CertDuplicateCertificateContext(certificate);
	++signer->csCertChain;
	return TRUE;
}

/* What a provider keeps for itself goes by the provider: it has one piece. */
static BOOL add_private_data(CRYPT_PROVIDER_DATA *data, CRYPT_PROVIDER_PRIVDATA *own)
{
	CRYPT_PROVIDER_PRIVDATA *place = NULL;
	if (own->cbStruct > sizeof *own)
		return refuse(ERROR_INVALID_PARAMETER);
	for (DWORD at = 0; !place && at < data->csProvPrivData; ++at)
		if (IsEqualGUID(&data->pasProvPrivData[at].gProviderID, &own->gProviderID))
			place = &data->pasProvPrivData[at];
	if (!place) {
		if (!(place = longer((void **)&data->pasProvPrivData, data->csProvPrivData, sizeof *place)))
			return FALSE;
		++data->csProvPrivData;
	}
	CopyMemory(place, own, own->cbStruct);
	return TRUE;
}
