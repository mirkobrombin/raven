/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* inetmib1.dll: the agent that tells a manager of networks about this computer's interfaces, addresses, routes and connections, by the
 * numbers RFC 1213 gives them. What it says comes from the functions of iphlpapi.dll. */
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include "snmpvalues.h"

#define EXPORT __declspec(dllexport)

enum { PDU_GET = 0xa0, PDU_GETNEXT = 0xa1, PDU_SET = 0xa3, NO_SUCH_NAME = 2, NOT_WRITABLE = 17, LONGEST = 32 };
enum { GROUP_SYSTEM = 1, GROUP_INTERFACES = 2, GROUP_IP = 4, GROUP_ICMP = 5, GROUP_TCP = 6, GROUP_UDP = 7 };

__declspec(dllimport) LPVOID WINAPI SnmpUtilMemAlloc(UINT size);
__declspec(dllimport) SNMPAPI WINAPI SnmpUtilOidCpy(AsnObjectIdentifier *to, AsnObjectIdentifier *from);
__declspec(dllimport) VOID WINAPI SnmpUtilVarBindFree(SnmpVarBind *binding);

static const UINT base[] = {1, 3, 6, 1, 2, 1};
/* The first is only claimed: its names belong to the service itself. */
static const UINT groups[] = {GROUP_SYSTEM, GROUP_INTERFACES, GROUP_IP, GROUP_ICMP, GROUP_TCP, GROUP_UDP};
static LONG told;

typedef struct {
	BYTE type;
	BYTE size;
	BYTE bytes[MAXLEN_IFDESCR + 1];
	DWORD number;
} value;

/* A name looked for: itself, or the first one after it. What is offered is kept when it is closer than what came before. */
typedef struct {
	const AsnObjectIdentifier *wanted;
	BOOL after;
	UINT best[LONGEST];
	UINT count;
	value found;
} search;

static int compare(const UINT *one, UINT one_count, const UINT *other, UINT other_count)
{
	for (UINT at = 0; at < one_count && at < other_count; ++at)
		if (one[at] != other[at])
			return one[at] < other[at] ? -1 : 1;
	return one_count == other_count ? 0 : one_count < other_count ? -1 : 1;
}

static void offer(search *seek, const UINT *path, UINT path_count, const UINT *index, UINT index_count, value given)
{
	UINT name[LONGEST];
	const UINT count = ARRAYSIZE(base) + path_count + index_count;
	CopyMemory(name, base, sizeof base);
	CopyMemory(name + ARRAYSIZE(base), path, path_count * sizeof *path);
	CopyMemory(name + ARRAYSIZE(base) + path_count, index, index_count * sizeof *index);
	const int order = compare(name, count, seek->wanted->ids, seek->wanted->idLength);
	if (seek->after ? order <= 0 : order != 0)
		return;
	if (seek->count && compare(name, count, seek->best, seek->count) >= 0)
		return;
	CopyMemory(seek->best, name, count * sizeof *name);
	seek->count = count;
	seek->found = given;
}

/* ---- The kinds of values ---- */

static value number_of(BYTE type, DWORD number) { return (value){.type = type, .number = number}; }

static value bytes_of(BYTE type, const void *bytes, DWORD size)
{
	value made = {.type = type, .size = (BYTE)min(size, MAXLEN_IFDESCR)};
	CopyMemory(made.bytes, bytes, made.size);
	return made;
}

static value address_of(DWORD address) { return bytes_of(ASN_IPADDRESS, &address, sizeof address); }

/* An address in a name is four numbers. */
static UINT address_index(UINT *index, DWORD address)
{
	const BYTE *const bytes = (const BYTE *)&address;
	for (UINT at = 0; at < 4; ++at)
		index[at] = bytes[at];
	return 4;
}

static UINT port_of(DWORD port) { return ntohs((u_short)port); }

/* ---- What the groups hold ---- */
