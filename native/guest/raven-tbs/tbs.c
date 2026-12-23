/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* tbs.dll, the way to the machine's security chip (TPM). Programs are told there is none, as on a computer without one: they keep their
 * keys by themselves then. No context is ever given out, so none that is handed back is valid. */
#include <windows.h>
#include <tbs.h>

/* Missing from winerror.h: the context is none that was given out. */
#ifndef TBS_E_INVALID_CONTEXT
#define TBS_E_INVALID_CONTEXT ((HRESULT)0x80284004)
#endif

#define EXPORT __declspec(dllexport)

EXPORT TBS_RESULT WINAPI Tbsi_Context_Create(PCTBS_CONTEXT_PARAMS parameters, PTBS_HCONTEXT context)
{
	if (!context)
		return (TBS_RESULT)TBS_E_INVALID_OUTPUT_POINTER;
	*context = NULL;
	return (TBS_RESULT)(parameters ? TBS_E_TPM_NOT_FOUND : TBS_E_BAD_PARAMETER);
}

EXPORT TBS_RESULT WINAPI Tbsi_GetDeviceInfo(UINT32 size, PVOID info)
{
	return (TBS_RESULT)(info && size ? TBS_E_TPM_NOT_FOUND : TBS_E_BAD_PARAMETER);
}

EXPORT WINBOOL WINAPI Tbsi_Is_Tpm_Present(void) { return FALSE; }

EXPORT TBS_RESULT WINAPI Tbsip_Context_Close(TBS_HCONTEXT context) { return (TBS_RESULT)TBS_E_INVALID_CONTEXT; }
EXPORT TBS_RESULT WINAPI Tbsip_Cancel_Commands(TBS_HCONTEXT context) { return (TBS_RESULT)TBS_E_INVALID_CONTEXT; }

EXPORT TBS_RESULT WINAPI Tbsip_Submit_Command(TBS_HCONTEXT context, TBS_COMMAND_LOCALITY locality, TBS_COMMAND_PRIORITY priority, PCBYTE command,
	UINT32 size, PBYTE result, PUINT32 room)
{
	return (TBS_RESULT)TBS_E_INVALID_CONTEXT;
}

EXPORT TBS_RESULT WINAPI Tbsi_Physical_Presence_Command(TBS_HCONTEXT context, PCBYTE input, UINT32 size, PBYTE output, PUINT32 room)
{
	return (TBS_RESULT)TBS_E_INVALID_CONTEXT;
}

EXPORT TBS_RESULT WINAPI Tbsi_Get_TCG_Log(TBS_HCONTEXT context, PBYTE log, PUINT32 room) { return (TBS_RESULT)TBS_E_INVALID_CONTEXT; }
EXPORT TBS_RESULT WINAPI Tbsi_Get_TCG_Log_Ex(UINT32 kind, PBYTE log, PUINT32 room) { return (TBS_RESULT)TBS_E_TPM_NOT_FOUND; }

EXPORT TBS_RESULT WINAPI Tbsi_Get_OwnerAuth(TBS_HCONTEXT context, TBS_OWNERAUTH_TYPE kind, PBYTE secret, PUINT32 room)
{
	return (TBS_RESULT)TBS_E_INVALID_CONTEXT;
}

EXPORT TBS_RESULT WINAPI Tbsi_Revoke_Attestation(void) { return (TBS_RESULT)TBS_E_TPM_NOT_FOUND; }
EXPORT TBS_RESULT WINAPI Tbsi_Create_Windows_Key(TBS_HANDLE key) { return (TBS_RESULT)TBS_E_TPM_NOT_FOUND; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	return TRUE;
}
