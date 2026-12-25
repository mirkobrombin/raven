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
