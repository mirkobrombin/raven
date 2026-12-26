/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* mgmtapi.dll: the manager's side of the management protocol: questions to the agents of other computers, the traps they send, and the names
 * that stand for numbers. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <string.h>
#include "snmpmessage.h"

#define EXPORT __declspec(dllexport)

enum { MGMT_TIMEOUT = 40, MGMT_SELECT_ERRORS, MGMT_TRAP_ERRORS, MGMT_TRAP_TWICE, MGMT_NO_TRAPS, MGMT_AGAIN, MGMT_BAD_CONTROL, MGMT_BAD_SESSION,
	MGMT_BAD_BUFFER };
enum { CONTROL_AGENT_PORT = 1, AGENT_PORT = 161, TRAP_PORT = 162, LONGEST_MESSAGE = 65507 };
enum { NAME_LONGEST = 64 };

__declspec(dllimport) LPVOID WINAPI SnmpUtilMemAlloc(UINT size);
__declspec(dllimport) VOID WINAPI SnmpUtilMemFree(LPVOID memory);
__declspec(dllimport) SNMPAPI WINAPI SnmpUtilOidCpy(AsnObjectIdentifier *to, AsnObjectIdentifier *from);
__declspec(dllimport) VOID WINAPI SnmpUtilVarBindListFree(SnmpVarBindList *list);

/* ---- Names ---- */

typedef struct {
	BYTE depth;
	WORD number;
	const char *name;
} known_name;
static const known_name names[] = {
#include "mgmtnames.inc"
};
/* Names without a point at their start stand under mib-2. */
static const UINT mib2[] = {1, 3, 6, 1, 2, 1};

/* A number, or a name, under a node of the table; `node` is -1 for the root and ARRAYSIZE(names) for what the table doesn't have. */
static int find_under(int node, const char *name, UINT length, UINT number)
{
	const int depth = node < 0 ? 0 : node < (int)ARRAYSIZE(names) ? names[node].depth : 0;
	if (node == (int)ARRAYSIZE(names))
		return node;
	for (int at = node + 1; at < (int)ARRAYSIZE(names) && names[at].depth > depth; ++at) {
		if (names[at].depth != depth + 1)
			continue;
		if (name ? (UINT)lstrlenA(names[at].name) == length && !memcmp(names[at].name, name, length) : names[at].number == number)
			return at;
	}
	return ARRAYSIZE(names);
}

EXPORT BOOL WINAPI SnmpMgrStrToOid(LPSTR text, AsnObjectIdentifier *name)
{
	UINT ids[SNMP_MAX_OID_LEN], count = 0;
	AsnObjectIdentifier found = {0, ids};
	int node = -1;
	if (!text || !name)
		return FALSE;
	if (!*text) {
		name->idLength = 0;
		name->ids = NULL;
		return TRUE;
	}
	if (*text != '.')
		for (; count < ARRAYSIZE(mib2); ++count)
			node = find_under(node, NULL, 0, ids[count] = mib2[count]);
	while (*text) {
		const char *const start = text;
		UINT number = 0;
		BOOL digits = TRUE;
		if (*text == '.') {
			++text;
			continue;
		}
		for (; *text && *text != '.'; ++text) {
			digits = digits && *text >= '0' && *text <= '9';
			number = number * 10 + (UINT)(*text - '0');
		}
		if (count == ARRAYSIZE(ids))
			return FALSE;
		node = find_under(node, digits ? NULL : start, (UINT)(text - start), number);
		if (!digits) {
			if (node == (int)ARRAYSIZE(names))
				return FALSE;
			number = names[node].number;
		}
		ids[count++] = number;
	}
	/* One number alone is no name. */
	if (count < 2)
		return FALSE;
	found.idLength = count;
	return SnmpUtilOidCpy(name, &found) != SNMPAPI_ERROR;
}

EXPORT BOOL WINAPI SnmpMgrOidToStr(AsnObjectIdentifier *name, LPSTR *text)
{
	const UINT below = ARRAYSIZE(mib2);
	int node = -1;
	UINT at = 0;
	char *out;
	if (!name || !text || !(*text = out = SnmpUtilMemAlloc(name->idLength * NAME_LONGEST + 1)))
		return FALSE;
	if (name->idLength > below && !memcmp(name->ids, mib2, sizeof mib2))
		for (; at < below; ++at)
			node = find_under(node, NULL, 0, name->ids[at]);
	for (const UINT start = at; at < name->idLength; ++at) {
		node = find_under(node, NULL, 0, name->ids[at]);
		if (at > start || !start || node == (int)ARRAYSIZE(names))
			*out++ = '.';
		if (node < (int)ARRAYSIZE(names)) {
			lstrcpynA(out, names[node].name, NAME_LONGEST - 1);
			out += lstrlenA(out);
		} else
			out += wsprintfA(out, "%d", (INT)name->ids[at]);
	}
	return TRUE;
}

/* ---- Questions ---- */

typedef struct {
	SOCKET socket;
	SOCKADDR_STORAGE agent;
	int agent_size;
	AsnOctetString community;
	INT timeout, retries;
} session;

static LONG last_request;

EXPORT LPVOID WINAPI SnmpMgrOpen(LPSTR agent, LPSTR community, INT timeout, INT retries)
{
	ADDRINFOA wanted = {0}, *found = NULL;
	SOCKADDR_STORAGE any = {0};
	session *opened;
	WSADATA data;
	int error;
	if ((error = WSAStartup(MAKEWORD(2, 2), &data))) {
		SetLastError(error);
		return NULL;
	}
	wanted.ai_socktype = SOCK_DGRAM;
	if ((error = getaddrinfo(agent, "161", &wanted, &found)) || !(opened = SnmpUtilMemAlloc(sizeof *opened))) {
		if (found)
			freeaddrinfo(found);
		WSACleanup();
		SetLastError(error ? (DWORD)error : ERROR_NOT_ENOUGH_MEMORY);
		return NULL;
	}
	CopyMemory(&opened->agent, found->ai_addr, found->ai_addrlen);
	opened->agent_size = (int)found->ai_addrlen;
	freeaddrinfo(found);
	opened->timeout = timeout;
	opened->retries = retries;
	any.ss_family = opened->agent.ss_family;
	opened->socket = socket(any.ss_family, SOCK_DGRAM, 0);
	opened->community.length = community ? (UINT)lstrlenA(community) : 0;
	opened->community.stream = SnmpUtilMemAlloc(opened->community.length + 1);
	if (opened->socket == INVALID_SOCKET || !opened->community.stream || bind(opened->socket, (SOCKADDR *)&any, opened->agent_size)) {
		error = opened->community.stream ? WSAGetLastError() : ERROR_NOT_ENOUGH_MEMORY;
		if (opened->socket != INVALID_SOCKET)
			closesocket(opened->socket);
		SnmpUtilMemFree(opened->community.stream);
		SnmpUtilMemFree(opened);
		WSACleanup();
		SetLastError(error);
		return NULL;
	}
	CopyMemory(opened->community.stream, community, opened->community.length);
	return opened;
}

EXPORT BOOL WINAPI SnmpMgrClose(LPVOID given)
{
	session *const opened = given;
	if (!opened) {
		SetLastError(MGMT_BAD_SESSION);
		return FALSE;
	}
	closesocket(opened->socket);
	SnmpUtilMemFree(opened->community.stream);
	SnmpUtilMemFree(opened);
	WSACleanup();
	return TRUE;
}

EXPORT BOOL WINAPI SnmpMgrCtl(LPVOID given, DWORD control, LPVOID in, DWORD in_size, LPVOID out, DWORD out_size, LPDWORD returned)
{
	session *const opened = given;
	(void)out, (void)out_size, (void)returned;
	if (control != CONTROL_AGENT_PORT) {
		SetLastError(MGMT_BAD_CONTROL);
		return FALSE;
	}
	if (!opened) {
		SetLastError(MGMT_BAD_SESSION);
		return FALSE;
	}
	if (!in || in_size < sizeof(UINT)) {
		SetLastError(MGMT_BAD_BUFFER);
		return FALSE;
	}
	/* The port stands at the same place in the addresses of both families. */
	((SOCKADDR_IN *)&opened->agent)->sin_port = htons((WORD)*(const UINT *)in);
	return TRUE;
}

/* Waits for the answer to a question; whatever else arrives meanwhile is passed over. */
static BOOL await_answer(const session *opened, BYTE *buffer, LONG request, snmp_message *answer)
{
	const ULONGLONG until = GetTickCount64() + (ULONGLONG)(opened->timeout > 0 ? opened->timeout : 0);
	for (;;) {
		const ULONGLONG now = GetTickCount64();
		const DWORD left = now < until ? (DWORD)(until - now) : 0;
		const TIMEVAL time = {(LONG)(left / 1000), (LONG)(left % 1000 * 1000)};
		fd_set ready;
		int size;
		FD_ZERO(&ready);
		FD_SET(opened->socket, &ready);
		if ((size = select(0, &ready, NULL, NULL, &time)) <= 0) {
			SetLastError(size ? MGMT_SELECT_ERRORS : MGMT_TIMEOUT);
			return FALSE;
		}
		/* An agent that isn't there answers with an error of the network, after which the wait goes on. */
		if ((size = recv(opened->socket, (char *)buffer, LONGEST_MESSAGE, 0)) <= 0)
			continue;
		if (read_snmp_message(buffer, (UINT)size, answer) && answer->kind == SNMP_ANSWER && answer->request == request)
			return TRUE;
		free_snmp_message(answer);
	}
}

EXPORT INT WINAPI SnmpMgrRequest(LPVOID given, BYTE kind, SnmpVarBindList *list, LONG *status, LONG *index)
{
	const session *const opened = given;
	snmp_message question = {.version = SNMP_VERSION_ONE, .kind = kind}, answer;
	BYTE *buffer, *bytes;
	BOOL answered = FALSE;
	UINT size;
	if (!opened || !list) {
		SetLastError(MGMT_BAD_SESSION);
		return FALSE;
	}
	if (!(buffer = SnmpUtilMemAlloc(LONGEST_MESSAGE)))
		return FALSE;
	question.community = opened->community;
	question.request = InterlockedIncrement(&last_request);
	question.bindings = *list;
	/* The same question every time, so that a late answer to the first one serves as well. */
	for (INT attempt = 0; !answered && attempt <= opened->retries; ++attempt) {
		if (!(bytes = write_snmp_message(&question, buffer, LONGEST_MESSAGE, &size)))
			break;
		if (sendto(opened->socket, (const char *)bytes, (int)size, 0, (const SOCKADDR *)&opened->agent, opened->agent_size) == SOCKET_ERROR) {
			SetLastError(WSAGetLastError());
			break;
		}
		answered = await_answer(opened, buffer, question.request, &answer);
	}
	SnmpUtilMemFree(buffer);
	if (!answered)
		return FALSE;
	*status = answer.status;
	*index = answer.index;
	/* An answer that refuses leaves the caller's values alone. */
	if (!answer.status) {
		SnmpUtilVarBindListFree(list);
		*list = answer.bindings;
		ZeroMemory(&answer.bindings, sizeof answer.bindings);
	}
	free_snmp_message(&answer);
	return TRUE;
}

/* ---- Traps ---- */

typedef struct trap {
	struct trap *next;
	snmp_message message;
	/* Whom it came from, as the network says. */
	BYTE source[4];
} trap;

static CRITICAL_SECTION trap_lock;
static HANDLE trap_arrived;
static SOCKET trap_socket = INVALID_SOCKET;
static trap *first_trap, **trap_end = &first_trap;

static DWORD WINAPI hear_traps(LPVOID buffer)
{
	for (;;) {
		SOCKADDR_IN from;
		int from_size = sizeof from;
		const int size = recvfrom(trap_socket, buffer, LONGEST_MESSAGE, 0, (SOCKADDR *)&from, &from_size);
		trap *heard;
		if (size == SOCKET_ERROR && WSAGetLastError() != WSAECONNRESET && WSAGetLastError() != WSAEMSGSIZE)
			break;
		if (size <= 0 || !(heard = SnmpUtilMemAlloc(sizeof *heard)))
			continue;
		if (!read_snmp_message(buffer, (UINT)size, &heard->message) || heard->message.kind != SNMP_TRAP_ONE) {
			free_snmp_message(&heard->message);
			SnmpUtilMemFree(heard);
			continue;
		}
		CopyMemory(heard->source, &from.sin_addr, sizeof heard->source);
		EnterCriticalSection(&trap_lock);
		*trap_end = heard;
		trap_end = &heard->next;
		SetEvent(trap_arrived);
		LeaveCriticalSection(&trap_lock);
	}
	SnmpUtilMemFree(buffer);
	return 0;
}

EXPORT BOOL WINAPI SnmpMgrTrapListen(HANDLE *available)
{
	SOCKADDR_IN here = {.sin_family = AF_INET, .sin_port = htons(TRAP_PORT)};
	HANDLE thread = NULL;
	LPVOID buffer = NULL;
	DWORD error = MGMT_TRAP_ERRORS;
	WSADATA data;
	EnterCriticalSection(&trap_lock);
	if (trap_arrived) {
		LeaveCriticalSection(&trap_lock);
		SetLastError(MGMT_TRAP_TWICE);
		return FALSE;
	}
	if (!WSAStartup(MAKEWORD(2, 2), &data)) {
		trap_arrived = CreateEventW(NULL, TRUE, FALSE, NULL);
		buffer = SnmpUtilMemAlloc(LONGEST_MESSAGE);
		trap_socket = socket(AF_INET, SOCK_DGRAM, 0);
		if (trap_arrived && buffer && trap_socket != INVALID_SOCKET && !bind(trap_socket, (SOCKADDR *)&here, sizeof here))
			thread = CreateThread(NULL, 0, hear_traps, buffer, 0, NULL);
		if (!thread) {
			if (trap_socket != INVALID_SOCKET)
				closesocket(trap_socket);
			if (trap_arrived)
				CloseHandle(trap_arrived);
			SnmpUtilMemFree(buffer);
			trap_socket = INVALID_SOCKET;
			trap_arrived = NULL;
			WSACleanup();
		}
	}
	if (thread) {
		CloseHandle(thread);
		if (available)
			*available = trap_arrived;
	}
	LeaveCriticalSection(&trap_lock);
	if (!thread)
		SetLastError(error);
	return thread != NULL;
}

/* An address as a value of the protocol, which its caller frees. */
static void give_address(AsnOctetString *address, const BYTE bytes[4])
{
	if (!address)
		return;
	address->stream = SnmpUtilMemAlloc(4);
	address->length = address->stream ? 4 : 0;
	address->dynamic = address->stream != NULL;
	if (address->stream)
		CopyMemory(address->stream, bytes, 4);
}

EXPORT BOOL WINAPI SnmpMgrGetTrapEx(AsnObjectIdentifier *enterprise, AsnOctetString *agent, AsnOctetString *source, INT *generic, INT *specific,
	AsnOctetString *community, DWORD *time, SnmpVarBindList *list)
{
	trap *given;
	EnterCriticalSection(&trap_lock);
	if ((given = first_trap) && !(first_trap = given->next))
		trap_end = &first_trap;
	if (!first_trap && trap_arrived)
		ResetEvent(trap_arrived);
	LeaveCriticalSection(&trap_lock);
	if (!given) {
		SetLastError(MGMT_NO_TRAPS);
		return FALSE;
	}
	/* What the caller asks for becomes the caller's; the rest is freed with the message. */
	if (enterprise) {
		*enterprise = given->message.enterprise;
		ZeroMemory(&given->message.enterprise, sizeof given->message.enterprise);
	}
	if (community) {
		*community = given->message.community;
		ZeroMemory(&given->message.community, sizeof given->message.community);
	}
	if (list) {
		*list = given->message.bindings;
		ZeroMemory(&given->message.bindings, sizeof given->message.bindings);
	}
	give_address(agent, given->message.agent);
	give_address(source, given->source);
	if (generic)
		*generic = given->message.generic;
	if (specific)
		*specific = given->message.specific;
	if (time)
		*time = given->message.time;
	free_snmp_message(&given->message);
	SnmpUtilMemFree(given);
	return TRUE;
}

EXPORT BOOL WINAPI SnmpMgrGetTrap(AsnObjectIdentifier *enterprise, AsnOctetString *agent, INT *generic, INT *specific, DWORD *time, SnmpVarBindList *list)
{
	return SnmpMgrGetTrapEx(enterprise, agent, NULL, generic, specific, NULL, time, list);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(module);
		InitializeCriticalSection(&trap_lock);
	}
	return TRUE;
}
