/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* clusapi.dll: failover clusters, which this computer is no part of. A program asks for the state of its node first and finds none. */
#include "absent.h"

#define FAILS(name, words) ANSWER(DWORD, name, words, ERROR_SERVICE_DOES_NOT_EXIST)
#define NONE(name, words) ANSWER(void *, name, words, nothing(ERROR_SERVICE_DOES_NOT_EXIST))
#define CLOSES(name, words) ANSWER(BOOL, name, words, nothing(ERROR_INVALID_HANDLE) != NULL)

EXPORT DWORD WINAPI GetNodeClusterState(LPCWSTR node, DWORD *state)
{
	if (!state)
		return ERROR_INVALID_PARAMETER;
	/* ClusterStateNotInstalled */
	*state = 0;
	return ERROR_SUCCESS;
}

EXPORT void WINAPI ClusterFreeMemory(void *memory)
{
	if (memory)
		LocalFree(memory);
}

CLOSES(CloseCluster, 1)
CLOSES(CloseClusterGroup, 1)
CLOSES(CloseClusterNetInterface, 1)
CLOSES(CloseClusterNetwork, 1)
CLOSES(CloseClusterNode, 1)
CLOSES(CloseClusterResource, 1)

FAILS(AddClusterResourceDependency, 2)
FAILS(BackupClusterDatabase, 2)
FAILS(CanResourceBeDependent, 2)
FAILS(ChangeClusterResourceGroup, 2)
FAILS(CloseClusterNotifyPort, 1)
FAILS(ClusterCloseEnum, 1)
FAILS(ClusterControl, 8)
FAILS(ClusterEnum, 5)
FAILS(ClusterGetEnumCount, 1)
FAILS(ClusterGroupCloseEnum, 1)
FAILS(ClusterGroupControl, 8)
FAILS(ClusterGroupEnum, 5)
FAILS(ClusterGroupGetEnumCount, 1)
FAILS(ClusterNetInterfaceControl, 8)
FAILS(ClusterNetworkCloseEnum, 1)
FAILS(ClusterNetworkControl, 8)
FAILS(ClusterNetworkEnum, 5)
FAILS(ClusterNetworkGetEnumCount, 1)
FAILS(ClusterNodeCloseEnum, 1)
FAILS(ClusterNodeControl, 8)
FAILS(ClusterNodeEnum, 5)
FAILS(ClusterNodeGetEnumCount, 1)
FAILS(ClusterRegBatchAddCommand, 6)
FAILS(ClusterRegBatchCloseNotification, 1)
FAILS(ClusterRegBatchReadCommand, 2)
FAILS(ClusterRegCloseBatch, 3)
FAILS(ClusterRegCloseBatchNotifyPort, 1)
FAILS(ClusterRegCloseKey, 1)
FAILS(ClusterRegCreateKey, 7)
FAILS(ClusterRegDeleteKey, 2)
FAILS(ClusterRegDeleteValue, 2)
FAILS(ClusterRegEnumKey, 5)
FAILS(ClusterRegEnumValue, 7)
FAILS(ClusterRegGetBatchNotification, 2)
FAILS(ClusterRegGetKeySecurity, 4)
FAILS(ClusterRegOpenKey, 4)
FAILS(ClusterRegQueryInfoKey, 8)
FAILS(ClusterRegQueryValue, 5)
FAILS(ClusterRegSetKeySecurity, 3)
FAILS(ClusterRegSetValue, 5)
FAILS(ClusterResourceCloseEnum, 1)
FAILS(ClusterResourceControl, 8)
FAILS(ClusterResourceEnum, 5)
FAILS(ClusterResourceGetEnumCount, 1)
FAILS(ClusterResourceTypeCloseEnum, 1)
FAILS(ClusterResourceTypeControl, 9)
FAILS(ClusterResourceTypeEnum, 5)
FAILS(ClusterResourceTypeGetEnumCount, 1)
FAILS(DeleteClusterGroup, 1)
FAILS(DeleteClusterResource, 1)
FAILS(DeleteClusterResourceType, 2)
FAILS(DestroyCluster, 4)
FAILS(DestroyClusterGroup, 1)
FAILS(EvictClusterNode, 1)
FAILS(EvictClusterNodeEx, 3)
FAILS(FailClusterResource, 1)
FAILS(GetClusterGroupState, 3)
FAILS(GetClusterInformation, 4)
FAILS(GetClusterNetInterface, 5)
FAILS(GetClusterNetInterfaceState, 1)
FAILS(GetClusterNetworkId, 3)
FAILS(GetClusterNetworkState, 1)
FAILS(GetClusterNodeId, 3)
FAILS(GetClusterNodeState, 1)
FAILS(GetClusterNotify, 6)
