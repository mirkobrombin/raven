/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* fwpuclnt.dll: the filters of the network, which the host has its own of. The service that would keep them does not run, and a program that
   wants to block traffic with them is told so rather than left to believe that it did. */
#include "absent.h"

#define FAILS(name, words) ANSWER(DWORD, name, words, EPT_S_NOT_REGISTERED)

typedef struct {
	UINT32 size;
	UINT8 *data;
} blob;

EXPORT void WINAPI FwpmFreeMemory0(void **memory)
{
	if (!memory)
		return;
	if (*memory)
		HeapFree(GetProcessHeap(), 0, *memory);
	*memory = NULL;
}

/* The name filters know a program by is that of its file on its device, in small letters. */
EXPORT DWORD WINAPI FwpmGetAppIdFromFileName0(PCWSTR path, blob **out)
{
	WCHAR drive[3], device[MAX_PATH];
	DWORD length, rest;
	blob *made;
	if (!path || !out)
		return ERROR_INVALID_PARAMETER;
	*out = NULL;
	if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return GetLastError();
	if (!path[0] || path[1] != L':')
		return ERROR_INVALID_NAME;
	drive[0] = path[0];
	drive[1] = L':';
	drive[2] = 0;
	if (!QueryDosDeviceW(drive, device, MAX_PATH))
		return GetLastError();
	length = lstrlenW(device);
	rest = lstrlenW(path + 2) + 1;
	if (!(made = HeapAlloc(GetProcessHeap(), 0, sizeof *made + (length + rest) * sizeof(WCHAR))))
		return ERROR_NOT_ENOUGH_MEMORY;
	made->size = (length + rest) * sizeof(WCHAR);
	made->data = (UINT8 *)(made + 1);
	CopyMemory(made->data, device, length * sizeof(WCHAR));
	CopyMemory((WCHAR *)made->data + length, path + 2, rest * sizeof(WCHAR));
	CharLowerBuffW((WCHAR *)made->data, length + rest - 1);
	*out = made;
	return ERROR_SUCCESS;
}

FAILS(FwpiExpandCriteria0, 5)
FAILS(FwpiFreeCriteria0, 2)
FAILS(FwpiVpnTriggerAddAppSids, 3)
FAILS(FwpiVpnTriggerAddFilePaths, 3)
FAILS(FwpiVpnTriggerAddSecurityDescriptor, 2)
FAILS(FwpiVpnTriggerConfigureParameters, 2)
FAILS(FwpiVpnTriggerEventSubscribe0, 5)
FAILS(FwpiVpnTriggerEventUnsubscribe0, 2)
FAILS(FwpiVpnTriggerInitializeNrptTriggering, 2)
FAILS(FwpiVpnTriggerRemoveAppSids, 1)
FAILS(FwpiVpnTriggerRemoveFilePaths, 1)
FAILS(FwpiVpnTriggerRemoveSecurityDescriptor, 1)
FAILS(FwpiVpnTriggerResetNrptTriggering, 1)
FAILS(FwpiVpnTriggerSetStateDisconnected, 2)
FAILS(FwpiVpnTriggerUninitializeNrptTriggering, 1)
FAILS(FwpmCalloutAdd0, 4)
FAILS(FwpmCalloutCreateEnumHandle0, 3)
FAILS(FwpmCalloutDeleteById0, 2)
FAILS(FwpmCalloutDeleteByKey0, 2)
FAILS(FwpmCalloutDestroyEnumHandle0, 2)
FAILS(FwpmCalloutEnum0, 5)
FAILS(FwpmCalloutGetById0, 3)
FAILS(FwpmCalloutGetByKey0, 3)
FAILS(FwpmCalloutGetSecurityInfoByKey0, 8)
FAILS(FwpmCalloutSetSecurityInfoByKey0, 7)
FAILS(FwpmCalloutSubscribeChanges0, 5)
FAILS(FwpmCalloutSubscriptionsGet0, 3)
FAILS(FwpmCalloutUnsubscribeChanges0, 2)
FAILS(FwpmConnectionCreateEnumHandle0, 3)
FAILS(FwpmConnectionDestroyEnumHandle0, 2)
FAILS(FwpmConnectionEnum0, 5)
FAILS(FwpmConnectionGetById0, 4)
FAILS(FwpmConnectionGetSecurityInfo0, 7)
FAILS(FwpmConnectionSetSecurityInfo0, 6)
FAILS(FwpmConnectionSubscribe0, 5)
FAILS(FwpmConnectionUnsubscribe0, 2)
FAILS(FwpmDiagnoseNetFailure0, 3)
FAILS(FwpmDynamicKeywordSubscribe0, 4)
FAILS(FwpmDynamicKeywordUnsubscribe0, 1)
FAILS(FwpmEngineClose0, 1)
FAILS(FwpmEngineGetOption0, 3)
FAILS(FwpmEngineGetSecurityInfo0, 7)
FAILS(FwpmEngineOpen0, 5)
FAILS(FwpmEngineSetOption0, 3)
FAILS(FwpmEngineSetSecurityInfo0, 6)
FAILS(FwpmEventProviderCreate0, 2)
FAILS(FwpmEventProviderDestroy0, 1)
FAILS(FwpmEventProviderFireNetEvent0, 4)
FAILS(FwpmEventProviderFireNetEventEx0, 5)
FAILS(FwpmEventProviderIsNetEventTypeEnabled0, 3)
FAILS(FwpmFilterAdd0, 4)
FAILS(FwpmFilterCreateEnumHandle0, 3)
FAILS(FwpmFilterDeleteById0, 3)
FAILS(FwpmFilterDeleteByKey0, 2)
FAILS(FwpmFilterDestroyEnumHandle0, 2)
FAILS(FwpmFilterEnum0, 5)
FAILS(FwpmFilterGetById0, 4)
FAILS(FwpmFilterGetByKey0, 3)
FAILS(FwpmFilterGetSecurityInfoByKey0, 8)
FAILS(FwpmFilterSetSecurityInfoByKey0, 7)
FAILS(FwpmFilterSubscribeChanges0, 5)
FAILS(FwpmFilterSubscriptionsGet0, 3)
FAILS(FwpmFilterUnsubscribeChanges0, 2)
FAILS(FwpmGetSidFromOnlineId0, 2)
FAILS(FwpmIPsecS2STunnelAddConditions0, 7)
FAILS(FwpmIPsecS2STunnelAddInterfaceToCompartment0, 3)
FAILS(FwpmIPsecS2STunnelGetInterfaceForCompartment0, 3)
FAILS(FwpmIPsecS2STunnelRemoveConditions0, 7)
FAILS(FwpmIPsecS2STunnelRemoveInterfaceFromCompartment0, 2)
FAILS(FwpmIPsecTunnelAdd0, 7)
FAILS(FwpmIPsecTunnelAdd1, 8)
FAILS(FwpmIPsecTunnelAdd2, 8)
FAILS(FwpmIPsecTunnelAdd3, 8)
FAILS(FwpmIPsecTunnelAddConditions0, 5)
FAILS(FwpmIPsecTunnelDeleteByKey0, 2)
FAILS(FwpmLayerCreateEnumHandle0, 3)
FAILS(FwpmLayerDestroyEnumHandle0, 2)
FAILS(FwpmLayerEnum0, 5)
FAILS(FwpmLayerGetById0, 3)
FAILS(FwpmLayerGetByKey0, 3)
FAILS(FwpmLayerGetSecurityInfoByKey0, 8)
FAILS(FwpmLayerSetSecurityInfoByKey0, 7)
FAILS(FwpmNetEventCreateEnumHandle0, 3)
FAILS(FwpmNetEventCreateEnumHandleEx, 4)
FAILS(FwpmNetEventDestroyEnumHandle0, 2)
FAILS(FwpmNetEventEnum0, 5)
FAILS(FwpmNetEventEnum1, 5)
FAILS(FwpmNetEventEnum2, 5)
FAILS(FwpmNetEventEnum3, 5)
FAILS(FwpmNetEventEnum4, 5)
FAILS(FwpmNetEventEnum5, 5)
FAILS(FwpmNetEventSubscribe0, 5)
FAILS(FwpmNetEventSubscribe1, 5)
FAILS(FwpmNetEventSubscribe2, 5)
FAILS(FwpmNetEventSubscribe3, 5)
FAILS(FwpmNetEventSubscribe4, 5)
FAILS(FwpmNetEventSubscriptionsGet0, 3)
