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
