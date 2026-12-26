/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The manager's side of the network management protocol: names and numbers, and questions to an agent this program plays itself on the
 * loopback address; then what the system's own agent says of the names it answers for. */
#include <winsock2.h>
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "network_management_answers.inc"
#endif

/* The structures of snmp.h, which 64-bit programs too have without gaps. */
#pragma pack(push, 4)
typedef struct { BYTE *stream; UINT length; BOOL dynamic; } octets;
typedef struct { UINT count; UINT *ids; } object;
typedef struct { BYTE kind; union { LONG number; ULONG gauge; ULONGLONG wide; octets text; object name; } value; } any;
typedef struct { object name; any value; } binding;
typedef struct { binding *list; UINT count; } bindings;
#pragma pack(pop)
enum { GET = 0xa0, GET_NEXT, ANSWER, SET };

static LPVOID (WINAPI *take_memory)(UINT);
static VOID (WINAPI *free_list)(bindings *);
static VOID (WINAPI *free_name)(object *);
static BOOL (WINAPI *to_text)(object *, LPSTR *), (WINAPI *to_name)(LPCSTR, object *);
static LPVOID (WINAPI *open_agent)(LPCSTR, LPCSTR, INT, INT);
static INT (WINAPI *ask_agent)(LPVOID, BYTE, bindings *, LONG *, LONG *);
static BOOL (WINAPI *close_agent)(LPVOID), (WINAPI *control)(LPVOID, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD);

static void note_name(const object *name)
{
	for (UINT at = 0; at < name->count; ++at)
		note(at ? ".%u" : "%u", name->ids[at]);
}

static object copied(const UINT *ids, UINT count)
{
	object made = {count, take_memory(count * sizeof *ids)};
	CopyMemory(made.ids, ids, count * sizeof *ids);
	return made;
}

static void names(void)
{
	static const char *const texts[] = {"1.3.6.1.2.1.1", ".1.3.6.1.2.1.1", "system", "system.sysDescr.0", ".iso.org.dod.internet.mgmt.mib-2.system.sysDescr.0",
		"interfaces.ifNumber.0", "2.1.0", "", "nothing", "ip.1.0", "enterprises.311", ".0.1", "1..2", "1.a", ".iso", "ifTable", ".iso.org",
		".iso.org.dod.internet.private.enterprises.311", ".iso.3.6", "SYSTEM", "System.sysdescr", "interfaces.ifTable.ifEntry.2.1", "interfaces.ifTable.2", ".", "..",
		"system.", ".system", "4294967295", "4294967296", "-1", " system", "system .1", "ip.ipAddrTable", ".iso.org.dod.internet.mgmt.mib-2", "mib-2", "1", ".1",
		".1.3.6.1.2.1.system"};
	for (int at = 0; at < (int)ARRAYSIZE(texts); ++at) {
		object made = {0};
		LPSTR back = NULL;
		const BOOL done = to_name(texts[at], &made);
		note("%s: %d ", texts[at], done);
		if (done) {
			const BOOL turned = to_text(&made, &back);
			note_name(&made);
			note(" back %d %s", turned, turned ? back : "none");
		}
		note("\n");
	}
	/* The names of the groups, their tables and the columns of these. */
	static const UINT groups[] = {1, 2, 3, 4, 5, 6, 7, 8, 11};
	for (int group = 0; group < (int)ARRAYSIZE(groups); ++group)
		for (UINT item = 0; item < 32; ++item) {
			UINT ids[] = {1, 3, 6, 1, 2, 1, groups[group], item, 1, 1};
			for (UINT count = item ? 8 : 7; count <= (item ? 10u : 7u); ++count) {
				object name = {count, ids};
				LPSTR text = NULL;
				to_text(&name, &text);
				note("%s%s", count == 8 || !item ? "" : " ", text ? text : "none");
			}
			note("\n");
		}
}

/* ---- An agent that shows what it is asked and answers from a list ---- */

static SOCKET agent;
static BYTE heard[16][256];
static int heard_size[16], heard_count;

static DWORD WINAPI answer(LPVOID own)
{
	const SOCKET socket = (SOCKET)own;
	for (;;) {
		SOCKADDR_IN from;
		int from_size = sizeof from;
		BYTE question[256], reply[512];
		const int size = recvfrom(socket, (char *)question, sizeof question, 0, (SOCKADDR *)&from, &from_size);
		int number = heard_count, at;
		if (size <= 0)
			return 0;
		if (number < (int)ARRAYSIZE(heard)) {
			CopyMemory(heard[number], question, size);
			heard_size[number] = size;
			++heard_count;
		}
		/* The version and the name of the community are short, so the kind of the message follows them at once. */
		at = 2 + 3 + 2 + question[2 + 3 + 1];
		const BYTE *const request = question + at + 2;
		const int request_size = 2 + request[1];
		static const BYTE values[] = {
			0x30, 0x12, 0x06, 0x08, 0x2b, 6, 1, 2, 1, 1, 1, 0, 0x04, 0x06, 'p', 'r', 'i', 'n', 't', 0xe4,
			0x30, 0x0f, 0x06, 0x08, 0x2b, 6, 1, 2, 1, 2, 1, 0, 0x02, 0x03, 0xfe, 0x79, 0x60,
			0x30, 0x11, 0x06, 0x08, 0x2b, 6, 1, 2, 1, 1, 3, 0, 0x43, 0x05, 0x00, 0xff, 0xff, 0xff, 0xfe,
			0x30, 0x14, 0x06, 0x08, 0x2b, 6, 1, 2, 1, 1, 2, 0, 0x06, 0x08, 0x2b, 6, 1, 4, 1, 0x82, 0x37, 0x01,
			0x30, 0x0f, 0x06, 0x0a, 0x2b, 6, 1, 2, 1, 4, 0x20, 1, 0x83, 0x40, 0x02, 0x01, 0x05};
		const int list_size = sizeof values, body = request_size + 3 + 3 + 2 + list_size;
		int out = 0;
		/* An answer to another question first, which must be passed over. */
		for (int round = 0; round < 2; ++round) {
			out = 0;
			reply[out++] = 0x30;
			reply[out++] = 0x81;
			reply[out++] = (BYTE)(at - 2 + 3 + body);
			CopyMemory(reply + out, question + 2, at - 2);
			out += at - 2;
			reply[out++] = ANSWER;
			reply[out++] = 0x81;
			reply[out++] = (BYTE)body;
			CopyMemory(reply + out, request, request_size);
			if (!round)
				reply[out + request_size - 1] ^= 0x55;
			out += request_size;
			reply[out++] = 2;
			reply[out++] = 1;
			reply[out++] = question[at] == SET ? 2 : 0;
			reply[out++] = 2;
			reply[out++] = 1;
			reply[out++] = question[at] == SET ? 1 : 0;
			reply[out++] = 0x30;
			reply[out++] = (BYTE)list_size;
			CopyMemory(reply + out, values, list_size);
			out += list_size;
			sendto(socket, (const char *)reply, out, 0, (const SOCKADDR *)&from, from_size);
		}
	}
}

static void note_value(const any *value)
{
	note(" type %x ", value->kind);
	switch (value->kind) {
	case 2:
		note("%d", (int)value->value.number);
		break;
	case 0x41: case 0x42: case 0x43:
		note("%u", (UINT)value->value.gauge);
		break;
	case 6:
		note_name(&value->value.name);
		break;
	case 4: case 0x40: case 0x44:
		for (UINT at = 0; at < value->value.text.length; ++at)
			note("%02x", value->value.text.stream[at]);
		break;
	}
}

static void ask(LPVOID session, const char *what, BYTE kind, bindings *list)
{
	LONG status = 77, wrong = 88;
	SetLastError(0);
	const INT done = ask_agent(session, kind, list, &status, &wrong);
	note("%s: %d status %d wrong %d left %u", what, done, (int)status, (int)wrong, list->count);
	if (!done)
		note(" error %u", (UINT)GetLastError());
	for (UINT at = 0; at < list->count; ++at) {
		note(" | ");
		note_name(&list->list[at].name);
		note_value(&list->list[at].value);
	}
	note("\n");
	free_list(list);
}

static bindings list_of(UINT count)
{
	bindings made = {take_memory(count * sizeof(binding)), count};
	return made;
}

static void questions(void)
{
	static const UINT described[] = {1, 3, 6, 1, 2, 1, 1, 1, 0}, large[] = {1, 3, 6, 1, 4, 1, 311, 70000, 4294967295u}, second[] = {2, 5, 128};
	SOCKADDR_IN here = {.sin_family = AF_INET};
	int size = sizeof here;
	WSADATA data;
	UINT port;
	WSAStartup(MAKEWORD(2, 2), &data);
	here.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	agent = socket(AF_INET, SOCK_DGRAM, 0);
	bind(agent, (SOCKADDR *)&here, sizeof here);
	getsockname(agent, (SOCKADDR *)&here, &size);
	port = ntohs(here.sin_port);
	const HANDLE answering = CreateThread(NULL, 0, answer, (LPVOID)agent, 0, NULL);
	LPVOID session = open_agent("127.0.0.1", "public", 2000, 1);
	note("session %d\n", session != NULL);
	SetLastError(0);
	const BOOL other = control(session, 7, &port, sizeof port, NULL, 0, NULL);
	const DWORD other_error = GetLastError();
	SetLastError(0);
	const BOOL small = control(session, 1, &port, 1, NULL, 0, NULL);
	const DWORD small_error = GetLastError();
	const BOOL moved = control(session, 1, &port, sizeof port, NULL, 0, NULL);
	note("control: %d/%u %d/%u %d\n", other, (UINT)other_error, small, (UINT)small_error, moved);

	bindings list = list_of(1);
	list.list[0].name = copied(described, ARRAYSIZE(described));
	list.list[0].value.kind = 5;
	ask(session, "get", GET, &list);
	list = list_of(2);
	list.list[0].name = copied(large, ARRAYSIZE(large));
	list.list[0].value.kind = 5;
	list.list[1].name = copied(second, ARRAYSIZE(second));
	list.list[1].value.kind = 5;
	ask(session, "next", GET_NEXT, &list);
	static const LONG numbers[] = {0, 127, 128, -128, -129, 65536, (LONG)0x80000000, 0x7fffffff};
	list = list_of(ARRAYSIZE(numbers));
	for (int at = 0; at < (int)ARRAYSIZE(numbers); ++at) {
		list.list[at].name = copied(second, ARRAYSIZE(second));
		list.list[at].value.kind = 2;
		list.list[at].value.value.number = numbers[at];
	}
	ask(session, "numbers", SET, &list);
	list = list_of(5);
	for (UINT at = 0; at < 5; ++at)
		list.list[at].name = copied(second, ARRAYSIZE(second));
	list.list[0].value.kind = 0x41;
	list.list[0].value.value.gauge = 0xffffffff;
	list.list[1].value.kind = 0x43;
	list.list[1].value.value.gauge = 0x80;
	list.list[2].value.kind = 6;
	list.list[2].value.value.name = copied(large, ARRAYSIZE(large));
	list.list[3].value.kind = 4;
	list.list[3].value.value.text = (octets){take_memory(3), 3, TRUE};
	CopyMemory(list.list[3].value.value.text.stream, "abc", 3);
	list.list[4].value.kind = 0x40;
	list.list[4].value.value.text = (octets){take_memory(4), 4, TRUE};
	list.list[4].value.value.text.stream[0] = 10;
	ask(session, "values", SET, &list);
	note("closed %d\n", close_agent(session));
	closesocket(agent);
	if (WaitForSingleObject(answering, 5000))
		note("the agent goes on\n");
	CloseHandle(answering);
	/* What the agent was asked, but for the number of the question. */
	for (int number = 0; number < heard_count; ++number) {
		const BYTE *const bytes = heard[number];
		const int kind = bytes[1] < 0x80 ? 2 + 3 + 2 + bytes[2 + 3 + 1] : 0, id = kind + 2;
		note("heard %d:", number);
		if (!kind || bytes[0] != 0x30)
			note(" a long one of %d", heard_size[number] > 128);
		else
			for (int at = kind; at < heard_size[number]; ++at)
				if (at != kind + 1 && (at < id || at >= id + 2 + bytes[id + 1]))
					note(" %02x", bytes[at]);
		note("\n");
	}
	/* Nobody answers there. */
	agent = socket(AF_INET, SOCK_DGRAM, 0);
	here.sin_port = 0;
	bind(agent, (SOCKADDR *)&here, sizeof here);
	getsockname(agent, (SOCKADDR *)&here, &size);
	port = ntohs(here.sin_port);
	session = open_agent("127.0.0.1", "public", 100, 2);
	control(session, 1, &port, sizeof port, NULL, 0, NULL);
	list = list_of(1);
	list.list[0].name = copied(described, ARRAYSIZE(described));
	list.list[0].value.kind = 5;
	ask(session, "nobody", GET, &list);
	u_long waiting = 0;
	int tries = 0;
	for (BYTE bytes[256]; !ioctlsocket(agent, FIONREAD, &waiting) && waiting && recv(agent, (char *)bytes, sizeof bytes, 0) > 0;)
		++tries;
	note("asked %d", tries);
	note(" times, closed %d", close_agent(session));
	note("\n");
	session = open_agent("nowhere.invalid", "public", 100, 1);
	note("nowhere %d\n", session != NULL);
}

/* ---- The system's own agent ---- */

static BOOL (WINAPI *query)(BYTE, bindings *, LONG *, LONG *);

static void look(const char *what, BYTE kind, const UINT *ids, UINT count)
{
	bindings list = list_of(1);
	LONG status = 77, wrong = 88;
	list.list[0].name = copied(ids, count);
	list.list[0].value.kind = 5;
	const BOOL done = query(kind, &list, &status, &wrong);
	note("%s: %d status %d wrong %d type %x name ", what, done, (int)status, (int)wrong, list.list[0].value.kind);
	note_name(&list.list[0].name);
	note("\n");
	free_list(&list);
}

static void own_agent(void)
{
	static const UINT number[] = {1, 3, 6, 1, 2, 1, 2, 1, 0}, whole[] = {1, 3, 6, 1, 2, 1, 2, 1}, nowhere[] = {1, 3, 6, 1, 2, 1, 2, 2, 1, 6, 9999},
		other[] = {1, 3, 6, 1, 4}, forwarding[] = {1, 3, 6, 1, 2, 1, 4, 1}, connections[] = {1, 3, 6, 1, 2, 1, 6, 8, 0}, received[] = {1, 3, 6, 1, 2, 1, 7};
	const HMODULE library = LoadLibraryW(L"inetmib1.dll");
	BOOL (WINAPI *const start)(DWORD, HANDLE *, object *) = (void *)GetProcAddress(library, "SnmpExtensionInit");
	HANDLE event = NULL;
	object region = {0};
	query = (void *)GetProcAddress(library, "SnmpExtensionQuery");
	const BOOL started = start(GetTickCount(), &event, &region);
	note("agent %d region ", started);
	note_name(&region);
	note("\n");
	look("a number", GET, number, ARRAYSIZE(number));
	look("no instance", GET, whole, ARRAYSIZE(whole));
	look("no such row", GET, nowhere, ARRAYSIZE(nowhere));
	look("another's", GET, other, ARRAYSIZE(other));
	look("the next one", GET_NEXT, whole, ARRAYSIZE(whole));
	look("forwarding", GET_NEXT, forwarding, ARRAYSIZE(forwarding));
	look("connections", GET_NEXT, connections, ARRAYSIZE(connections));
	look("datagrams", GET_NEXT, received, ARRAYSIZE(received));
	look("changing", SET, number, ARRAYSIZE(number));
}

void raven_entry(void)
{
	const HMODULE values = LoadLibraryW(L"snmpapi.dll"), manager = LoadLibraryW(L"mgmtapi.dll");
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	take_memory = (void *)GetProcAddress(values, "SnmpUtilMemAlloc");
	free_list = (void *)GetProcAddress(values, "SnmpUtilVarBindListFree");
	free_name = (void *)GetProcAddress(values, "SnmpUtilOidFree");
	to_text = (void *)GetProcAddress(manager, "SnmpMgrOidToStr");
	to_name = (void *)GetProcAddress(manager, "SnmpMgrStrToOid");
	open_agent = (void *)GetProcAddress(manager, "SnmpMgrOpen");
	ask_agent = (void *)GetProcAddress(manager, "SnmpMgrRequest");
	close_agent = (void *)GetProcAddress(manager, "SnmpMgrClose");
	control = (void *)GetProcAddress(manager, "SnmpMgrCtl");
	names();
	questions();
	own_agent();
	measured_end();
}
