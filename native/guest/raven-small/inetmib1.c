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

/* Numbers that lie one after another, the first of them being the one the manager calls by `first`. */
static void offer_numbers(search *seek, UINT group, UINT first, const DWORD *numbers, UINT count, const BYTE *types)
{
	static const UINT none = 0;
	for (UINT at = 0; at < count; ++at) {
		const UINT path[] = {group, first + at};
		offer(seek, path, 2, &none, 1, number_of(types ? types[at] : ASN_COUNTER32, numbers[at]));
	}
}

static void offer_row(search *seek, UINT group, UINT table, const UINT *index, UINT index_count, const value *columns, UINT count)
{
	for (UINT at = 0; at < count; ++at) {
		const UINT path[] = {group, table, 1, at + 1};
		if (columns[at].type)
			offer(seek, path, 4, index, index_count, columns[at]);
	}
}

typedef DWORD(WINAPI *table_reader)(void *, DWORD *, BOOL);

/* A table of the network's functions, which starts with the number of its rows; none counts as one without rows. */
static void *read_table(table_reader read)
{
	DWORD size = 0;
	void *table = NULL;
	for (int attempt = 0; attempt < 4; ++attempt) {
		const DWORD error = read(table, &size, TRUE);
		if (!error && table)
			return table;
		if (table)
			HeapFree(GetProcessHeap(), 0, table);
		table = NULL;
		if (error && error != ERROR_INSUFFICIENT_BUFFER && error != ERROR_BUFFER_OVERFLOW)
			break;
		size = max(size, sizeof(DWORD));
		if (!(table = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size)))
			break;
	}
	if (table)
		HeapFree(GetProcessHeap(), 0, table);
	return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DWORD));
}

static const value no_details = {.type = ASN_OBJECTIDENTIFIER};

static void offer_interfaces(search *seek)
{
	MIB_IFTABLE *const table = read_table((table_reader)GetIfTable);
	if (!table)
		return;
	const BYTE type = ASN_INTEGER;
	offer_numbers(seek, GROUP_INTERFACES, 1, &table->dwNumEntries, 1, &type);
	for (DWORD at = 0; at < table->dwNumEntries; ++at) {
		const MIB_IFROW *const row = &table->table[at];
		const UINT index = row->dwIndex;
		const value columns[] = {number_of(ASN_INTEGER, row->dwIndex), bytes_of(ASN_OCTETSTRING, row->bDescr, row->dwDescrLen),
			number_of(ASN_INTEGER, row->dwType), number_of(ASN_INTEGER, row->dwMtu), number_of(ASN_GAUGE32, row->dwSpeed),
			bytes_of(ASN_OCTETSTRING, row->bPhysAddr, row->dwPhysAddrLen), number_of(ASN_INTEGER, row->dwAdminStatus),
			number_of(ASN_INTEGER, row->dwOperStatus >= IF_OPER_STATUS_CONNECTED ? 1 : 2), number_of(ASN_TIMETICKS, row->dwLastChange),
			number_of(ASN_COUNTER32, row->dwInOctets), number_of(ASN_COUNTER32, row->dwInUcastPkts), number_of(ASN_COUNTER32, row->dwInNUcastPkts),
			number_of(ASN_COUNTER32, row->dwInDiscards), number_of(ASN_COUNTER32, row->dwInErrors), number_of(ASN_COUNTER32, row->dwInUnknownProtos),
			number_of(ASN_COUNTER32, row->dwOutOctets), number_of(ASN_COUNTER32, row->dwOutUcastPkts), number_of(ASN_COUNTER32, row->dwOutNUcastPkts),
			number_of(ASN_COUNTER32, row->dwOutDiscards), number_of(ASN_COUNTER32, row->dwOutErrors), number_of(ASN_GAUGE32, row->dwOutQLen), no_details};
		offer_row(seek, GROUP_INTERFACES, 2, &index, 1, columns, ARRAYSIZE(columns));
	}
	HeapFree(GetProcessHeap(), 0, table);
}

static void offer_addresses(search *seek)
{
	MIB_IPADDRTABLE *const table = read_table((table_reader)GetIpAddrTable);
	for (DWORD at = 0; table && at < table->dwNumEntries; ++at) {
		const MIB_IPADDRROW *const row = &table->table[at];
		UINT index[4];
		const value columns[] = {address_of(row->dwAddr), number_of(ASN_INTEGER, row->dwIndex), address_of(row->dwMask),
			number_of(ASN_INTEGER, row->dwBCastAddr), number_of(ASN_INTEGER, row->dwReasmSize)};
		offer_row(seek, GROUP_IP, 20, index, address_index(index, row->dwAddr), columns, ARRAYSIZE(columns));
	}
	HeapFree(GetProcessHeap(), 0, table);
}

static void offer_routes(search *seek)
{
	MIB_IPFORWARDTABLE *const table = read_table((table_reader)GetIpForwardTable);
	for (DWORD at = 0; table && at < table->dwNumEntries; ++at) {
		const MIB_IPFORWARDROW *const row = &table->table[at];
		UINT index[4];
		const value columns[] = {address_of(row->dwForwardDest), number_of(ASN_INTEGER, row->dwForwardIfIndex),
			number_of(ASN_INTEGER, row->dwForwardMetric1), number_of(ASN_INTEGER, row->dwForwardMetric2), number_of(ASN_INTEGER, row->dwForwardMetric3),
			number_of(ASN_INTEGER, row->dwForwardMetric4), address_of(row->dwForwardNextHop), number_of(ASN_INTEGER, row->dwForwardType),
			number_of(ASN_INTEGER, row->dwForwardProto), number_of(ASN_INTEGER, row->dwForwardAge), address_of(row->dwForwardMask),
			number_of(ASN_INTEGER, row->dwForwardMetric5), no_details};
		offer_row(seek, GROUP_IP, 21, index, address_index(index, row->dwForwardDest), columns, ARRAYSIZE(columns));
	}
	HeapFree(GetProcessHeap(), 0, table);
}

static void offer_neighbours(search *seek)
{
	MIB_IPNETTABLE *const table = read_table((table_reader)GetIpNetTable);
	for (DWORD at = 0; table && at < table->dwNumEntries; ++at) {
		const MIB_IPNETROW *const row = &table->table[at];
		UINT index[5] = {row->dwIndex};
		const value columns[] = {number_of(ASN_INTEGER, row->dwIndex), bytes_of(ASN_OCTETSTRING, row->bPhysAddr, row->dwPhysAddrLen),
			address_of(row->dwAddr), number_of(ASN_INTEGER, row->dwType)};
		offer_row(seek, GROUP_IP, 22, index, 1 + address_index(index + 1, row->dwAddr), columns, ARRAYSIZE(columns));
	}
	HeapFree(GetProcessHeap(), 0, table);
}

static void offer_ip(search *seek)
{
	static const BYTE types[] = {ASN_INTEGER, ASN_INTEGER, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32,
		ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32, ASN_INTEGER, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32,
		ASN_COUNTER32, ASN_COUNTER32};
	MIB_IPSTATS all;
	if (!GetIpStatistics(&all)) {
		const DWORD numbers[] = {all.dwForwarding, all.dwDefaultTTL, all.dwInReceives, all.dwInHdrErrors, all.dwInAddrErrors, all.dwForwDatagrams,
			all.dwInUnknownProtos, all.dwInDiscards, all.dwInDelivers, all.dwOutRequests, all.dwOutDiscards, all.dwOutNoRoutes, all.dwReasmTimeout,
			all.dwReasmReqds, all.dwReasmOks, all.dwReasmFails, all.dwFragOks, all.dwFragFails, all.dwFragCreates};
		offer_numbers(seek, GROUP_IP, 1, numbers, ARRAYSIZE(numbers), types);
		offer_numbers(seek, GROUP_IP, 23, &all.dwRoutingDiscards, 1, NULL);
	}
	offer_addresses(seek);
	offer_routes(seek);
	offer_neighbours(seek);
}

static void offer_icmp(search *seek)
{
	MIB_ICMP all;
	if (!GetIcmpStatistics(&all)) {
		offer_numbers(seek, GROUP_ICMP, 1, (const DWORD *)&all.stats.icmpInStats, 13, NULL);
		offer_numbers(seek, GROUP_ICMP, 14, (const DWORD *)&all.stats.icmpOutStats, 13, NULL);
	}
}

static void offer_tcp(search *seek)
{
	static const BYTE types[] = {ASN_INTEGER, ASN_INTEGER, ASN_INTEGER, ASN_INTEGER, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32,
		ASN_GAUGE32, ASN_COUNTER32, ASN_COUNTER32, ASN_COUNTER32};
	MIB_TCPSTATS all;
	if (!GetTcpStatistics(&all)) {
		const DWORD numbers[] = {all.dwRtoAlgorithm, all.dwRtoMin, all.dwRtoMax, all.dwMaxConn, all.dwActiveOpens, all.dwPassiveOpens,
			all.dwAttemptFails, all.dwEstabResets, all.dwCurrEstab, all.dwInSegs, all.dwOutSegs, all.dwRetransSegs};
		const DWORD last[] = {all.dwInErrs, all.dwOutRsts};
		offer_numbers(seek, GROUP_TCP, 1, numbers, ARRAYSIZE(numbers), types);
		offer_numbers(seek, GROUP_TCP, 14, last, ARRAYSIZE(last), NULL);
	}
	MIB_TCPTABLE *const table = read_table((table_reader)GetTcpTable);
	for (DWORD at = 0; table && at < table->dwNumEntries; ++at) {
		const MIB_TCPROW *const row = &table->table[at];
		const UINT remote = row->dwState == MIB_TCP_STATE_LISTEN ? 0 : port_of(row->dwRemotePort);
		UINT index[10];
		address_index(index, row->dwLocalAddr);
		index[4] = port_of(row->dwLocalPort);
		address_index(index + 5, row->dwRemoteAddr);
		index[9] = remote;
		const value columns[] = {number_of(ASN_INTEGER, row->dwState), address_of(row->dwLocalAddr), number_of(ASN_INTEGER, index[4]),
			address_of(row->dwRemoteAddr), number_of(ASN_INTEGER, remote)};
		offer_row(seek, GROUP_TCP, 13, index, ARRAYSIZE(index), columns, ARRAYSIZE(columns));
	}
	HeapFree(GetProcessHeap(), 0, table);
}

static void offer_udp(search *seek)
{
	MIB_UDPSTATS all;
	if (!GetUdpStatistics(&all)) {
		const DWORD numbers[] = {all.dwInDatagrams, all.dwNoPorts, all.dwInErrors, all.dwOutDatagrams};
		offer_numbers(seek, GROUP_UDP, 1, numbers, ARRAYSIZE(numbers), NULL);
	}
	MIB_UDPTABLE *const table = read_table((table_reader)GetUdpTable);
	for (DWORD at = 0; table && at < table->dwNumEntries; ++at) {
		const MIB_UDPROW *const row = &table->table[at];
		UINT index[5];
		address_index(index, row->dwLocalAddr);
		index[4] = port_of(row->dwLocalPort);
		const value columns[] = {address_of(row->dwLocalAddr), number_of(ASN_INTEGER, index[4])};
		offer_row(seek, GROUP_UDP, 5, index, ARRAYSIZE(index), columns, ARRAYSIZE(columns));
	}
	HeapFree(GetProcessHeap(), 0, table);
}

static void offer_group(search *seek, UINT group)
{
	switch (group) {
	case GROUP_INTERFACES: offer_interfaces(seek); break;
	case GROUP_IP: offer_ip(seek); break;
	case GROUP_ICMP: offer_icmp(seek); break;
	case GROUP_TCP: offer_tcp(seek); break;
	case GROUP_UDP: offer_udp(seek); break;
	}
}

/* ---- Answers ---- */

static BOOL store(SnmpVarBind *binding, const UINT *ids, UINT count, const value *given)
{
	UINT nothing[2] = {0, 0};
	SnmpVarBind made = {.value = {.asnType = ASN_NULL}};
	AsnObjectIdentifier name = {count, (UINT *)ids}, details = {2, nothing};
	if (!SnmpUtilOidCpy(&made.name, &name))
		return FALSE;
	if (given) {
		made.value.asnType = given->type;
		if (given->type == ASN_OCTETSTRING || given->type == ASN_IPADDRESS) {
			if (!(made.value.asnValue.string.stream = SnmpUtilMemAlloc(given->size + 1u))) {
				SnmpUtilVarBindFree(&made);
				return FALSE;
			}
			CopyMemory(made.value.asnValue.string.stream, given->bytes, given->size);
			made.value.asnValue.string.length = given->size;
			made.value.asnValue.string.dynamic = TRUE;
		} else if (given->type == ASN_OBJECTIDENTIFIER) {
			if (!SnmpUtilOidCpy(&made.value.asnValue.object, &details)) {
				made.value.asnType = ASN_NULL;
				SnmpUtilVarBindFree(&made);
				return FALSE;
			}
		} else
			made.value.asnValue.gauge = given->number;
	}
	SnmpUtilVarBindFree(binding);
	*binding = made;
	return TRUE;
}

/* The next name after the one given. One that no group has any more gets the name behind the group, which another agent answers. */
static INT answer_next(SnmpVarBind *binding)
{
	UINT past[ARRAYSIZE(base) + 1];
	CopyMemory(past, base, sizeof base);
	for (UINT at = 0; at < ARRAYSIZE(groups); ++at) {
		past[ARRAYSIZE(base)] = groups[at] + 1;
		if (compare(binding->name.ids, binding->name.idLength, past, ARRAYSIZE(past)) >= 0 && at + 1 < ARRAYSIZE(groups))
			continue;
		search seek = {.wanted = &binding->name, .after = TRUE};
		offer_group(&seek, groups[at]);
		return (seek.count ? store(binding, seek.best, seek.count, &seek.found) : store(binding, past, ARRAYSIZE(past), NULL)) ? 0 : NO_SUCH_NAME;
	}
	return 0;
}

static INT answer_same(SnmpVarBind *binding)
{
	if (binding->name.idLength <= ARRAYSIZE(base) || compare(binding->name.ids, ARRAYSIZE(base), base, ARRAYSIZE(base)))
		return 0;
	search seek = {.wanted = &binding->name};
	offer_group(&seek, binding->name.ids[ARRAYSIZE(base)]);
	return seek.count && store(binding, seek.best, seek.count, &seek.found) ? 0 : NO_SUCH_NAME;
}

/* ---- What the service calls ---- */

static AsnObjectIdentifier region(UINT at)
{
	static UINT names[ARRAYSIZE(groups)][ARRAYSIZE(base) + 1];
	CopyMemory(names[at], base, sizeof base);
	names[at][ARRAYSIZE(base)] = groups[at];
	return (AsnObjectIdentifier){ARRAYSIZE(names[at]), names[at]};
}

EXPORT BOOL WINAPI SnmpExtensionInit(DWORD started, HANDLE *trap, AsnObjectIdentifier *first)
{
	static HANDLE event;
	(void)started;
	if (!event)
		event = CreateEventW(NULL, FALSE, FALSE, NULL);
	*trap = event;
	*first = region(0);
	InterlockedExchange(&told, 1);
	return TRUE;
}

EXPORT BOOL WINAPI SnmpExtensionInitEx(AsnObjectIdentifier *next)
{
	const LONG at = InterlockedIncrement(&told) - 1;
	if (at < 1 || at >= (LONG)ARRAYSIZE(groups)) {
		*next = (AsnObjectIdentifier){0, NULL};
		return FALSE;
	}
	*next = region(at);
	return TRUE;
}

EXPORT BOOL WINAPI SnmpExtensionQuery(BYTE kind, SnmpVarBindList *list, LONG *status, LONG *wrong)
{
	*status = 0;
	*wrong = 0;
	for (UINT at = 0; at < list->len && !*status; ++at) {
		*status = kind == PDU_SET ? NOT_WRITABLE : kind == PDU_GETNEXT ? answer_next(&list->list[at]) : answer_same(&list->list[at]);
		if (*status)
			*wrong = at + 1;
	}
	return TRUE;
}

/* Nothing here happens that a manager would have to be told of. */
EXPORT BOOL WINAPI SnmpExtensionTrap(AsnObjectIdentifier *enterprise, INT *generic, INT *specific, DWORD *time, SnmpVarBindList *list)
{
	(void)enterprise, (void)generic, (void)specific, (void)time, (void)list;
	return FALSE;
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
