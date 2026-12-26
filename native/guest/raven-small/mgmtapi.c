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
