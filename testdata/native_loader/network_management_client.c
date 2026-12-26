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
