/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* qwave.dll: the priority of what a socket sends. A flow's traffic type becomes the mark its packets carry, which the host's network reads. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <qos2.h>

#define EXPORT __declspec(dllexport)
#define FLOWS 256
#define TAG 0x65766177

typedef struct {
	DWORD tag;
	CRITICAL_SECTION guard;
	struct {
		ULONG id;
		SOCKET socket;
		QOS_TRAFFIC_TYPE kind;
		ULONG mark;
		QOS_FLOWRATE_OUTGOING rate;
	} flows[FLOWS];
	ULONG next;
} client;

static client *known(HANDLE handle)
{
	client *const self = handle;
	if (self && handle != INVALID_HANDLE_VALUE && self->tag == TAG)
		return self;
	SetLastError(ERROR_INVALID_HANDLE);
	return NULL;
}

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* The code points Windows gives the traffic types. */
static ULONG mark_of(QOS_TRAFFIC_TYPE kind)
{
	static const BYTE marks[] = {0, 8, 40, 40, 56, 56};
	return (ULONG)kind < sizeof marks ? marks[kind] : 0;
}

static void mark(SOCKET socket, ULONG point)
{
	const int value = (int)(point << 2);
	if (setsockopt(socket, IPPROTO_IP, IP_TOS, (const char *)&value, sizeof value))
		setsockopt(socket, IPPROTO_IPV6, IPV6_TCLASS, (const char *)&value, sizeof value);
}

EXPORT WINBOOL WINAPI QOSCreateHandle(PQOS_VERSION version, PHANDLE out)
{
	client *self;
	if (!version || !out || version->MajorVersion != 1 || version->MinorVersion)
		return refuse(ERROR_INVALID_PARAMETER);
	if (!(self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self)))
		return refuse(ERROR_NOT_ENOUGH_MEMORY);
	InitializeCriticalSection(&self->guard);
	self->tag = TAG;
	*out = self;
	return TRUE;
}

EXPORT WINBOOL WINAPI QOSCloseHandle(HANDLE handle)
{
	client *const self = known(handle);
	if (!self)
		return FALSE;
	for (int index = 0; index < FLOWS; ++index)
		if (self->flows[index].id)
			mark(self->flows[index].socket, 0);
	self->tag = 0;
	DeleteCriticalSection(&self->guard);
	HeapFree(GetProcessHeap(), 0, self);
	return TRUE;
}

EXPORT WINBOOL WINAPI QOSAddSocketToFlow(HANDLE handle, SOCKET socket, PSOCKADDR destination, QOS_TRAFFIC_TYPE kind, DWORD flags, PQOS_FLOWID flow)
{
	client *const self = known(handle);
	int type, size = sizeof type, slot = -1;
	if (!self)
		return FALSE;
	if (!flow || (ULONG)kind > QOSTrafficTypeControl)
		return refuse(ERROR_INVALID_PARAMETER);
	if (getsockopt(socket, SOL_SOCKET, SO_TYPE, (char *)&type, &size))
		return refuse(WSAGetLastError());
	EnterCriticalSection(&self->guard);
	for (int index = 0; index < FLOWS && slot < 0; ++index)
		if (!self->flows[index].id)
			slot = index;
	if (slot >= 0) {
		/* A flow a program has already takes another socket when its number is given. */
		*flow = self->flows[slot].id = *flow ? *flow : ++self->next;
		self->flows[slot].socket = socket;
		self->flows[slot].kind = kind;
		mark(socket, self->flows[slot].mark = mark_of(kind));
	}
	LeaveCriticalSection(&self->guard);
	return slot >= 0 || refuse(ERROR_NO_SYSTEM_RESOURCES);
}

EXPORT WINBOOL WINAPI QOSRemoveSocketFromFlow(HANDLE handle, SOCKET socket, QOS_FLOWID flow, DWORD flags)
{
	client *const self = known(handle);
	BOOL found = FALSE;
	if (!self)
		return FALSE;
	EnterCriticalSection(&self->guard);
	/* Without a socket all of the flow goes. */
	for (int index = 0; index < FLOWS; ++index)
		if (self->flows[index].id && self->flows[index].id == flow && (!socket || self->flows[index].socket == socket)) {
			mark(self->flows[index].socket, 0);
			self->flows[index].id = 0;
			found = TRUE;
		}
	LeaveCriticalSection(&self->guard);
	return found || refuse(ERROR_NOT_FOUND);
}

EXPORT WINBOOL WINAPI QOSSetFlow(HANDLE handle, QOS_FLOWID flow, QOS_SET_FLOW operation, ULONG size, PVOID data, DWORD flags, LPOVERLAPPED overlapped)
{
	client *const self = known(handle);
	BOOL found = FALSE;
	if (!self)
		return FALSE;
	if (!data || flags || size < (operation == QOSSetOutgoingRate ? sizeof(QOS_FLOWRATE_OUTGOING) : sizeof(DWORD)) || (ULONG)operation > QOSSetOutgoingDSCPValue)
		return refuse(ERROR_INVALID_PARAMETER);
	if (operation != QOSSetOutgoingRate && *(const DWORD *)data > (operation == QOSSetTrafficType ? QOSTrafficTypeControl : 63))
		return refuse(ERROR_INVALID_PARAMETER);
	EnterCriticalSection(&self->guard);
	for (int index = 0; index < FLOWS; ++index)
		if (self->flows[index].id && self->flows[index].id == flow) {
			found = TRUE;
			if (operation == QOSSetOutgoingRate) {
				self->flows[index].rate = *(const QOS_FLOWRATE_OUTGOING *)data;
				continue;
			}
			if (operation == QOSSetTrafficType)
				self->flows[index].kind = *(const QOS_TRAFFIC_TYPE *)data;
			self->flows[index].mark = operation == QOSSetTrafficType ? mark_of(self->flows[index].kind) : *(const DWORD *)data;
			mark(self->flows[index].socket, self->flows[index].mark);
		}
	LeaveCriticalSection(&self->guard);
	return found || refuse(ERROR_NOT_FOUND);
}

EXPORT WINBOOL WINAPI QOSQueryFlow(HANDLE handle, QOS_FLOWID flow, QOS_QUERY_FLOW operation, PULONG size, PVOID data, DWORD flags, LPOVERLAPPED overlapped)
{
	client *const self = known(handle);
	union {
		QOS_FLOW_FUNDAMENTALS measured;
		QOS_PACKET_PRIORITY priority;
		QOS_FLOWRATE_OUTGOING rate;
	} answer;
	ULONG needed;
	BOOL found = FALSE;
	if (!self)
		return FALSE;
	if (!size || (ULONG)operation > QOSQueryOutgoingRate)
		return refuse(ERROR_INVALID_PARAMETER);
	ZeroMemory(&answer, sizeof answer);
	needed = operation == QOSQueryFlowFundamentals ? sizeof answer.measured : operation == QOSQueryPacketPriority ? sizeof answer.priority : sizeof answer.rate;
	EnterCriticalSection(&self->guard);
	for (int index = 0; index < FLOWS && !found; ++index)
		if (self->flows[index].id && self->flows[index].id == flow) {
			found = TRUE;
			if (operation == QOSQueryPacketPriority)
				answer.priority.ConformantDSCPValue = answer.priority.NonConformantDSCPValue = self->flows[index].mark;
			else if (operation == QOSQueryOutgoingRate)
				answer.rate = self->flows[index].rate;
		}
	LeaveCriticalSection(&self->guard);
	if (!found)
		return refuse(ERROR_NOT_FOUND);
	if (*size < needed || !data) {
		*size = needed;
		return refuse(ERROR_INSUFFICIENT_BUFFER);
	}
	CopyMemory(data, &answer, *size = needed);
	return TRUE;
}

EXPORT WINBOOL WINAPI QOSEnumerateFlows(HANDLE handle, PULONG size, PVOID data)
{
	client *const self = known(handle);
	ULONG count = 0, ids[FLOWS];
	if (!self)
		return FALSE;
	if (!size)
		return refuse(ERROR_INVALID_PARAMETER);
	EnterCriticalSection(&self->guard);
	for (int index = 0; index < FLOWS; ++index)
		if (self->flows[index].id)
			ids[count++] = self->flows[index].id;
	LeaveCriticalSection(&self->guard);
	if (*size < (count + 1) * sizeof(ULONG) || !data) {
		*size = (count + 1) * sizeof(ULONG);
		return refuse(ERROR_INSUFFICIENT_BUFFER);
	}
	*(ULONG *)data = count;
	CopyMemory((ULONG *)data + 1, ids, count * sizeof *ids);
	*size = (count + 1) * sizeof(ULONG);
	return TRUE;
}

/* The path is not measured, so nothing is ever told about it. */
EXPORT WINBOOL WINAPI QOSNotifyFlow(HANDLE handle, QOS_FLOWID flow, QOS_NOTIFY_FLOW operation, PULONG size, PVOID data, DWORD flags, LPOVERLAPPED overlapped)
{
	return known(handle) && refuse(ERROR_NOT_SUPPORTED);
}
EXPORT WINBOOL WINAPI QOSCancel(HANDLE handle, LPOVERLAPPED overlapped) { return known(handle) != NULL; }
EXPORT WINBOOL WINAPI QOSStartTrackingClient(HANDLE handle, PSOCKADDR destination, DWORD flags) { return known(handle) != NULL; }
EXPORT WINBOOL WINAPI QOSStopTrackingClient(HANDLE handle, PSOCKADDR destination, DWORD flags) { return known(handle) != NULL; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
