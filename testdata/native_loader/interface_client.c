#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0600
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <windns.h>

/* A program reads how the machine is networked before it opens its first socket: how many interfaces there are, a row for each, and one
   row by index, and the LUID and name the newer calls know each interface by. Every answer has to agree with the others, and a bad
   request has to fail the way Windows fails it. */
typedef char mib_if_row_is_860_bytes[sizeof(MIB_IFROW) == 860 ? 1 : -1];
typedef char mib_if_row2_is_1352_bytes[sizeof(MIB_IF_ROW2) == 1352 ? 1 : -1];

static int failure;

static void expect(int condition, int code)
{
	if (!condition && !failure)
		failure = code;
}

static void zero(void *buffer, unsigned size)
{
	BYTE *bytes = buffer;
	for (unsigned at = 0; at < size; ++at)
		bytes[at] = 0;
}

static int same_name(const WCHAR *left, const WCHAR *right)
{
	for (unsigned at = 0; at < 256; ++at)
		if (left[at] != right[at])
			return 0;
	return 1;
}

int raven_entry(void)
{
	ULONG count = 0;
	expect(GetNumberOfInterfaces(&count) == NO_ERROR && count > 0, 1);

	ULONG size = 0;
	expect(GetIfTable(NULL, &size, 0) == ERROR_INSUFFICIENT_BUFFER && size >= sizeof(MIB_IFTABLE), 2);
	MIB_IFTABLE *table = LocalAlloc(LMEM_FIXED, size);
	expect(table != NULL, 3);
	if (!table)
		return failure;
	expect(GetIfTable(table, &size, 0) == NO_ERROR, 4);
	expect(table->dwNumEntries == count, 5);
	expect(size == 4 + count * sizeof(MIB_IFROW), 6);

	for (DWORD at = 0; at < table->dwNumEntries; ++at) {
		const MIB_IFROW *row = &table->table[at];
		expect(row->dwIndex != 0, 7);
		expect(row->dwDescrLen <= MAXLEN_IFDESCR, 8);
		expect(row->dwPhysAddrLen <= MAXLEN_PHYSADDR, 9);
		// The name is a wide string in a fixed field, so a terminator has to be somewhere in it.
		int terminated = 0;
		for (unsigned character = 0; character < 256; ++character)
			terminated |= row->wszName[character] == 0;
		expect(terminated, 10);
		// The same interface, asked for by the index the row carries, is described the same way.
		MIB_IFROW one;
		zero(&one, sizeof one);
		one.dwIndex = row->dwIndex;
		expect(GetIfEntry(&one) == NO_ERROR, 11);
		expect(same_name(one.wszName, row->wszName), 12);
		expect(one.dwType == row->dwType && one.dwMtu == row->dwMtu, 13);
		expect(one.dwDescrLen == row->dwDescrLen, 14);
		for (DWORD character = 0; character < one.dwDescrLen; ++character)
			expect(one.bDescr[character] == row->bDescr[character], 15);
		// The index, the LUID and the interface's name lead to one another, wide and narrow alike; the LUID carries the type.
		NET_LUID luid, back;
		NET_IFINDEX index = 0;
		WCHAR name[IF_MAX_STRING_SIZE + 1];
		char narrow[IF_MAX_STRING_SIZE + 1];
		luid.Value = back.Value = 0;
		expect(ConvertInterfaceIndexToLuid(row->dwIndex, &luid) == NO_ERROR && luid.Value != 0, 21);
		expect(luid.Info.IfType == row->dwType, 22);
		expect(ConvertInterfaceLuidToIndex(&luid, &index) == NO_ERROR && index == row->dwIndex, 23);
		expect(ConvertInterfaceLuidToNameW(&luid, name, IF_MAX_STRING_SIZE + 1) == NO_ERROR && name[0], 24);
		expect(ConvertInterfaceNameToLuidW(name, &back) == NO_ERROR && back.Value == luid.Value, 25);
		back.Value = 0;
		expect(ConvertInterfaceLuidToNameA(&luid, narrow, sizeof narrow) == NO_ERROR && narrow[0] == (char)name[0], 26);
		expect(ConvertInterfaceNameToLuidA(narrow, &back) == NO_ERROR && back.Value == luid.Value, 27);
		// A name buffer of two characters cannot hold any name.
		expect(ConvertInterfaceLuidToNameW(&luid, name, 2) == ERROR_NOT_ENOUGH_MEMORY, 28);
	}

	// An index or a name no interface could have is refused.
	NET_LUID none;
	none.Value = 0;
	expect(ConvertInterfaceIndexToLuid(0x7fffffffu, &none) == ERROR_FILE_NOT_FOUND, 29);
	expect(ConvertInterfaceNameToLuidW(L"no such interface", &none) == ERROR_INVALID_NAME, 30);
	expect(ConvertInterfaceIndexToLuid(1, NULL) == ERROR_INVALID_PARAMETER, 31);

	// The resolver's settings: the DNS servers as an IP4_ARRAY, asked for its length first unless the host has none, and the host name
	// in a block the call allocates and LocalFree releases.
	DWORD length = 0;
	const DNS_STATUS servers = DnsQueryConfig(DnsConfigDnsServerList, 0, NULL, NULL, NULL, &length);
	expect(servers == DNS_ERROR_NO_DNS_SERVERS || (servers == ERROR_MORE_DATA && length >= 8 && (length - 4) % 4 == 0), 32);
	if (servers == ERROR_MORE_DATA) {
		IP4_ARRAY *list = LocalAlloc(LMEM_FIXED, length);
		DWORD room = length;
		expect(list && DnsQueryConfig(DnsConfigDnsServerList, 0, NULL, NULL, list, &room) == NO_ERROR, 33);
		expect(list && list->AddrCount == (length - 4) / 4 && list->AddrArray[0] != 0, 34);
		LocalFree(list);
	}
	WCHAR *host = NULL;
	length = 0;
	expect(DnsQueryConfig(DnsConfigHostName_W, DNS_CONFIG_FLAG_ALLOC, NULL, NULL, &host, &length) == NO_ERROR && host && host[0], 35);
	expect(host && length >= 4 && host[length / 2 - 1] == 0, 36);
	expect(!host || LocalFree(host) == NULL, 37);

	// An index no interface has is refused, as Windows refuses it.
	MIB_IFROW missing;
	zero(&missing, sizeof missing);
	missing.dwIndex = 0x7fffffffu;
	expect(GetIfEntry(&missing) == ERROR_INVALID_PARAMETER, 16);

	// A table one byte short of the rows is refused, and the size it needs comes back.
	ULONG short_size = size - 1;
	expect(GetIfTable(table, &short_size, 0) == ERROR_INSUFFICIENT_BUFFER, 17);
	expect(short_size == size, 18);

	// The sorted order lists the rows by index.
	expect(GetIfTable(table, &size, 1) == NO_ERROR, 19);
	for (DWORD at = 1; at < table->dwNumEntries; ++at)
		expect(table->table[at - 1].dwIndex < table->table[at].dwIndex, 20);

	// The newer table holds the same interfaces in MIB_IF_ROW2 records, in a block the call allocates and FreeMibTable releases; each
	// row agrees with the older one, and GetIfEntry2 finds it again by its index or by its LUID.
	MIB_IF_TABLE2 *rows = NULL;
	expect(GetIfTable2(&rows) == NO_ERROR && rows && rows->NumEntries == count, 40);
	for (ULONG at = 0; rows && at < rows->NumEntries; ++at) {
		const MIB_IF_ROW2 *row = &rows->Table[at];
		MIB_IFROW old;
		zero(&old, sizeof old);
		old.dwIndex = row->InterfaceIndex;
		expect(row->InterfaceIndex != 0 && GetIfEntry(&old) == NO_ERROR, 41);
		expect(row->Type == old.dwType && row->Mtu == old.dwMtu && row->PhysicalAddressLength == old.dwPhysAddrLen, 42);
		NET_LUID luid;
		luid.Value = 0;
		expect(ConvertInterfaceIndexToLuid(row->InterfaceIndex, &luid) == NO_ERROR && luid.Value == row->InterfaceLuid.Value, 43);
		expect(row->Alias[0] && row->Description[0] && row->AdminStatus == NET_IF_ADMIN_STATUS_UP, 44);
		expect(row->OperStatus == (old.dwOperStatus == IF_OPER_STATUS_OPERATIONAL ? IfOperStatusUp : IfOperStatusDown), 45);
		MIB_IF_ROW2 one;
		zero(&one, sizeof one);
		one.InterfaceIndex = row->InterfaceIndex;
		expect(GetIfEntry2(&one) == NO_ERROR && one.InterfaceLuid.Value == row->InterfaceLuid.Value && one.Mtu == row->Mtu, 46);
		zero(&one, sizeof one);
		one.InterfaceLuid = row->InterfaceLuid;
		expect(GetIfEntry2(&one) == NO_ERROR && one.InterfaceIndex == row->InterfaceIndex && same_name(one.Alias, row->Alias), 47);
	}
	FreeMibTable(rows);
	rows = NULL;
	expect(GetIfTable2Ex(MibIfTableNormal, &rows) == NO_ERROR && rows && rows->NumEntries == count, 49);
	FreeMibTable(rows);
	MIB_IF_ROW2 absent;
	zero(&absent, sizeof absent);
	absent.InterfaceIndex = 0x7fffffffu;
	expect(GetIfEntry2(&absent) == ERROR_FILE_NOT_FOUND, 50);
	expect(GetIfTable2(NULL) == ERROR_INVALID_PARAMETER && GetIfEntry2(NULL) == ERROR_INVALID_PARAMETER, 51);

	LocalFree(table);
	return failure;
}
