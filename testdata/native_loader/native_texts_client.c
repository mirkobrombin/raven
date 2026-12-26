/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Small functions of ntdll that work on texts, addresses, bits, identifiers and lists: what each answers to good and to bad arguments. */
#include <winsock2.h>
#include <windows.h>
#include <in6addr.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "native_texts_answers.inc"
#endif

typedef struct { USHORT length, room; WCHAR *text; } wide_counted;
typedef struct { USHORT length, room; char *text; } counted;
typedef struct { ULONG size; ULONG *bits; } bit_map;

static HMODULE ntdll;

#define NATIVE(result, name, ...) \
	static result (NTAPI *name)(__VA_ARGS__); \
	if (!name && !(name = (void *)GetProcAddress(ntdll, #name))) { \
		note("%s missing\n", #name); \
		return; \
	}

static void bytes(const void *data, int count)
{
	for (int at = 0; at < count; ++at)
		note("%02x", ((const BYTE *)data)[at]);
}

static void wide(const wide_counted *text)
{
	note("%d/%d [", text->length, text->room);
	for (int at = 0; text->text && at < text->length / 2; ++at)
		note(text->text[at] < 127 && text->text[at] > 31 ? "%c" : "<%x>", text->text[at]);
	note("]");
}

static void ethernet(void)
{
	NATIVE(char *, RtlEthernetAddressToStringA, const BYTE *, char *)
	NATIVE(WCHAR *, RtlEthernetAddressToStringW, const BYTE *, WCHAR *)
	NATIVE(LONG, RtlEthernetStringToAddressA, const char *, const char **, BYTE *)
	NATIVE(LONG, RtlEthernetStringToAddressW, const WCHAR *, const WCHAR **, BYTE *)
	static const BYTE address[] = {0, 1, 0xab, 0xcd, 0xef, 0x9f};
	static const char *const texts[] = {"00-01-AB-CD-EF-9F", "00:01:ab:cd:ef:9f", "0-1-2-3-4-5", "00-01-AB-CD-EF", "00-01-AB-CD-EF-9F-11", "0001abcdef9f", "001-02-03-04-05-06", "00-01-AB-CD-EF-9G", "00-01-AB-CD-EF-9F x",
		"", " 00-01-AB-CD-EF-9F", "00-01:AB-CD-EF-9F", "0x-01-AB-CD-EF-9F", "00--AB-CD-EF-9F", "-00-01-AB-CD-EF-9F"};
	char text[32];
	WCHAR wide_text[32];
	const char *end = RtlEthernetAddressToStringA(address, text);
	note("ethernet %s %d", text, (int)(end - text));
	const WCHAR *wide_end = RtlEthernetAddressToStringW(address, wide_text);
	note(" %ls %d\n", wide_text, (int)(wide_end - wide_text));
	for (int at = 0; at < ARRAYSIZE(texts); ++at) {
		BYTE out[6];
		const char *stop = NULL;
		const WCHAR *wide_stop = NULL;
		memset(out, 0xee, sizeof out);
		LONG status = RtlEthernetStringToAddressA(texts[at], &stop, out);
		note("\"%s\" %x %d ", texts[at], (UINT)status, stop ? (int)(stop - texts[at]) : -1);
		bytes(out, 6);
		for (int unit = 0; (wide_text[unit] = (WCHAR)texts[at][unit]); ++unit)
			;
		memset(out, 0xee, sizeof out);
		status = RtlEthernetStringToAddressW(wide_text, &wide_stop, out);
		note(" %x %d ", (UINT)status, wide_stop ? (int)(wide_stop - wide_text) : -1);
		bytes(out, 6);
		note("\n");
	}
}

static void addresses(void)
{
	NATIVE(LONG, RtlIpv6StringToAddressA, const char *, const char **, IN6_ADDR *)
	NATIVE(LONG, RtlIpv6StringToAddressExA, const char *, IN6_ADDR *, ULONG *, USHORT *)
	static const char *const texts[] = {"::", "::1", "1:2:3:4:5:6:7:8", "fe80::1%12", "[::1]:80", "::ffff:1.2.3.4", "1:2:3", "::1 ", "12345::", "1::2::3", "", ":", ":::", "1:2:3:4:5:6:7:8:9", "abcd::EF", "::1.2.3", "::1.2.3.400",
		"g::", "1::", "0:0:0:0:0:0:0:0", "1:2:3:4:5:6:1.2.3.4", "::0x1"};
	for (int at = 0; at < ARRAYSIZE(texts); ++at) {
		IN6_ADDR out;
		const char *stop = NULL;
		ULONG scope = 0xeeee;
		USHORT port = 0xeeee;
		memset(&out, 0xab, sizeof out);
		LONG status = RtlIpv6StringToAddressA(texts[at], &stop, &out);
		note("\"%s\" %x %d ", texts[at], (UINT)status, stop ? (int)(stop - texts[at]) : -1);
		if (!status)
			bytes(&out, 16);
		memset(&out, 0xab, sizeof out);
		status = RtlIpv6StringToAddressExA(texts[at], &out, &scope, &port);
		note(" %x", (UINT)status);
		if (!status) {
			note(" ");
			bytes(&out, 16);
			note(" %x %x", (UINT)scope, port);
		}
		note("\n");
	}
}

static void bits(void)
{
	NATIVE(ULONG, RtlNumberOfSetBitsUlongPtr, ULONG_PTR)
	NATIVE(ULONG, RtlNumberOfSetBitsInRange, bit_map *, ULONG, ULONG)
	NATIVE(ULONG, RtlNumberOfClearBitsInRange, bit_map *, ULONG, ULONG)
	NATIVE(void, RtlCopyBitMap, bit_map *, bit_map *, ULONG)
	NATIVE(void, RtlExtractBitMap, bit_map *, bit_map *, ULONG, ULONG)
	NATIVE(void, RtlClearBit, bit_map *, ULONG)
	ULONG from[4] = {0x12345678, 0x9abcdef0, 0x0f0f0f0f, 0xffffffff}, to[4];
	bit_map source = {100, from}, target = {100, to};
	note("bits %d", (int)RtlNumberOfSetBitsUlongPtr(0));
	note(" %d", (int)RtlNumberOfSetBitsUlongPtr(~(ULONG_PTR)0));
	note(" %d", (int)RtlNumberOfSetBitsUlongPtr(0x12345678));
	note("\n");
	static const ULONG ranges[][2] = {{0, 100}, {0, 32}, {5, 60}, {31, 2}, {99, 1}, {99, 5}, {100, 1}, {0, 101}, {3, 0}};
	for (int at = 0; at < ARRAYSIZE(ranges); ++at) {
		const ULONG set = RtlNumberOfSetBitsInRange(&source, ranges[at][0], ranges[at][1]);
		note("range %d", (int)ranges[at][0]);
		note(" %d", (int)ranges[at][1]);
		note(": %d", (int)set);
		note(" %d", (int)RtlNumberOfClearBitsInRange(&source, ranges[at][0], ranges[at][1]));
		note("\n");
	}
	static const ULONG places[] = {0, 1, 31, 32, 37, 99};
	for (int at = 0; at < ARRAYSIZE(places); ++at) {
		source.size = 60;
		target.size = 128;
		memset(to, 0x55, sizeof to);
		RtlCopyBitMap(&source, &target, places[at] < 68 ? places[at] : 68);
		note("copy %d: %08x %08x %08x %08x", (int)places[at], (UINT)to[0], (UINT)to[1], (UINT)to[2], (UINT)to[3]);
		source.size = 128;
		target.size = 29;
		memset(to, 0x55, sizeof to);
		RtlExtractBitMap(&source, &target, places[at], 29);
		note(" extract %08x %08x\n", (UINT)to[0], (UINT)to[1]);
	}
	RtlClearBit(&source, 3);
	RtlClearBit(&source, 127);
	note("cleared %08x %08x\n", (UINT)from[0], (UINT)from[3]);
}

static void texts(void)
{
	NATIVE(LONG, RtlInitStringEx, counted *, const char *)
	NATIVE(void, RtlInitUTF8String, counted *, const char *)
	NATIVE(LONG, RtlInitUTF8StringEx, counted *, const char *)
	NATIVE(void, RtlInitUnicodeString, wide_counted *, const WCHAR *)
	NATIVE(BOOLEAN, RtlDoesNameContainWildCards, const wide_counted *)
	NATIVE(BOOLEAN, RtlIsNameInUnUpcasedExpression, const wide_counted *, const wide_counted *, BOOLEAN, const WCHAR *)
	NATIVE(LONG, RtlGetIntegerAtom, const WCHAR *, USHORT *)
	NATIVE(LONG, RtlConvertLCIDToString, ULONG, ULONG, ULONG, WCHAR *, ULONG)
	NATIVE(BOOLEAN, RtlLCIDToCultureName, ULONG, wide_counted *)
	NATIVE(BOOLEAN, RtlCultureNameToLCID, const wide_counted *, ULONG *)
	NATIVE(const WCHAR *, RtlGetNtSystemRoot, void)
	NATIVE(WCHAR *, RtlFindUnicodeSubstring, const wide_counted *, const wide_counted *, BOOLEAN)
	counted narrow = {7, 7, (char *)7};
	LONG status = RtlInitStringEx(&narrow, NULL);
	note("null %x %d %d %d", (UINT)status, narrow.length, narrow.room, narrow.text != NULL);
	status = RtlInitStringEx(&narrow, "four");
	note(" text %x %d %d", (UINT)status, narrow.length, narrow.room);
	status = RtlInitUTF8StringEx(&narrow, "five!");
	note(" %x %d %d", (UINT)status, narrow.length, narrow.room);
	RtlInitUTF8String(&narrow, "sixsix");
	note(" %d %d\n", narrow.length, narrow.room);
	char *const large = VirtualAlloc(NULL, 0x20000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	memset(large, 'a', 0x1ffff);
	narrow.length = narrow.room = 7;
	status = RtlInitStringEx(&narrow, large);
	note("long %x %x %x", (UINT)status, narrow.length, narrow.room);
	RtlInitUTF8String(&narrow, large);
	note(" %x %x", narrow.length, narrow.room);
	large[0xfffe] = 0;
	status = RtlInitStringEx(&narrow, large);
	note(" %x %x %x\n", (UINT)status, narrow.length, narrow.room);
	static const WCHAR *const names[] = {L"plain.txt", L"a*b", L"a?b", L"a<b", L"a>b", L"a\"b", L"", L"a.b*", L"folder*\\file", L"*"};
	for (int at = 0; at < ARRAYSIZE(names); ++at) {
		wide_counted name;
		RtlInitUnicodeString(&name, names[at]);
		note("wild %ls", names[at]);
		note(" %d", RtlDoesNameContainWildCards(&name));
		note("\n");
	}
	static const WCHAR *const pairs[][2] = {{L"*.txt", L"File.TXT"}, {L"FILE.*", L"file.txt"}, {L"f?le", L"FILE"}, {L"abc", L"ABC"}, {L"", L""}, {L"a*c", L"abd"}};
	for (int at = 0; at < ARRAYSIZE(pairs); ++at) {
		wide_counted expression, name;
		RtlInitUnicodeString(&expression, pairs[at][0]);
		RtlInitUnicodeString(&name, pairs[at][1]);
		note("expression %ls", pairs[at][0]);
		note(" %ls", pairs[at][1]);
		note(" %d", RtlIsNameInUnUpcasedExpression(&expression, &name, TRUE, NULL));
		note(" %d\n", RtlIsNameInUnUpcasedExpression(&expression, &name, FALSE, NULL));
	}
	static const WCHAR *const atoms[] = {L"#1", L"#49151", L"#49152", L"#65535", L"#65536", L"#0", L"#", L"12", L"#12a", L"# 12", L"#-1", L"##1", L"#00012"};
	for (int at = 0; at < ARRAYSIZE(atoms); ++at) {
		USHORT atom = 0xeeee;
		const LONG found = RtlGetIntegerAtom(atoms[at], &atom);
		note("atom %ls %x %x\n", atoms[at], (UINT)(BYTE)found, atom);
	}
	static const ULONG numbers[][4] = {{0x409, 16, 4, 20}, {0x409, 16, 8, 9}, {0x409, 16, 8, 8}, {1033, 10, 0, 20}, {1033, 10, 6, 6}, {7, 8, 4, 20}, {0xffffffff, 2, 0, 40}, {5, 7, 0, 20}, {0, 16, 0, 20}, {0, 16, 2, 20}, {0x12345678, 16, 4, 20}};
	for (int at = 0; at < ARRAYSIZE(numbers); ++at) {
		WCHAR text[64];
		for (int unit = 0; unit < 45; ++unit)
			text[unit] = '-';
		text[45] = 0;
		status = RtlConvertLCIDToString(numbers[at][0], numbers[at][1], numbers[at][2], text, numbers[at][3]);
		note("number %x %d %d %d: %x %ls\n", (UINT)numbers[at][0], (int)numbers[at][1], (int)numbers[at][2], (int)numbers[at][3], (UINT)status, text);
	}
	static const ULONG locales[] = {0x409, 0x410, 0x7f, 0, 0x400, 0x800, 0x9, 0x1000, 0x12345, 0xc0a, 0x10407};
	for (int at = 0; at < ARRAYSIZE(locales); ++at) {
		WCHAR room[90];
		wide_counted name = {0, sizeof room, room};
		const BOOLEAN found = RtlLCIDToCultureName(locales[at], &name);
		note("culture %x %d ", (UINT)locales[at], found);
		if (found)
			wide(&name);
		name.length = 0;
		name.room = 8;
		note(" %d", RtlLCIDToCultureName(locales[at], &name));
		note(" %d", name.room);
		note("\n");
	}
	static const WCHAR *const cultures[] = {L"en-US", L"it-IT", L"EN-us", L"", L"xx-YY", L"en", L"nonsense", L"de-DE_phoneb"};
	for (int at = 0; at < ARRAYSIZE(cultures); ++at) {
		wide_counted name;
		ULONG number = 0xeeee;
		RtlInitUnicodeString(&name, cultures[at]);
		const BOOLEAN found = RtlCultureNameToLCID(&name, &number);
		note("number of %ls %d %x\n", cultures[at], found, (UINT)number);
	}
	const WCHAR *const root = RtlGetNtSystemRoot();
	note("root %d\n", root && root[1] == ':' && !lstrcmpiW(root + 2, L"\\Windows"));
	static const WCHAR *const parts[][2] = {{L"abcabc", L"bc"}, {L"abcabc", L"BC"}, {L"abc", L"abcd"}, {L"abc", L""}, {L"", L"a"}, {L"abc", L"abc"}};
	for (int at = 0; at < ARRAYSIZE(parts); ++at) {
		wide_counted all, part;
		RtlInitUnicodeString(&all, parts[at][0]);
		RtlInitUnicodeString(&part, parts[at][1]);
		const WCHAR *const same = RtlFindUnicodeSubstring(&all, &part, FALSE), *const any = RtlFindUnicodeSubstring(&all, &part, TRUE);
		note("part %ls %ls %d %d\n", parts[at][0], parts[at][1], same ? (int)(same - all.text) : -1, any ? (int)(any - all.text) : -1);
	}
}

static void identifiers(void)
{
	NATIVE(LONG, RtlLengthSidAsUnicodeString, PSID, ULONG *)
	NATIVE(BOOLEAN, RtlIsCapabilitySid, PSID)
	NATIVE(BOOLEAN, RtlIsPackageSid, PSID)
	NATIVE(LONG, RtlGetAppContainerSidType, PSID, int *)
	NATIVE(LONG, RtlCheckTokenMembership, HANDLE, PSID, BOOLEAN *)
	NATIVE(LONG, RtlCheckTokenMembershipEx, HANDLE, PSID, ULONG, BOOLEAN *)
	NATIVE(LONG, RtlCheckTokenCapability, HANDLE, PSID, BOOLEAN *)
	NATIVE(BOOLEAN, RtlOwnerAcesPresent, PACL)
	NATIVE(BOOLEAN, RtlIsUntrustedObject, HANDLE, PSECURITY_DESCRIPTOR, BOOLEAN *)
	static const struct {
		BYTE authority;
		BYTE count;
		DWORD parts[11];
	} sids[] = {{1, 1, {0}}, {5, 1, {18}}, {5, 2, {32, 544}}, {5, 2, {32, 545}}, {15, 2, {2, 1}}, {15, 8, {2, 1, 2, 3, 4, 5, 6, 7}}, {15, 2, {3, 1}}, {15, 9, {3, 1024, 1, 2, 3, 4, 5, 6, 7}},
		{15, 11, {2, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10}}, {5, 5, {21, 4000000000u, 1, 2, 3}}, {15, 1, {2}}, {15, 0, {0}}, {16, 1, {8192}}, {3, 1, {4}}, {15, 3, {3, 1, 2}}};
	(void)RtlIsUntrustedObject;
	for (int at = 0; at < ARRAYSIZE(sids); ++at) {
		BYTE room[SECURITY_MAX_SID_SIZE];
		SID *const sid = (SID *)room;
		SID_IDENTIFIER_AUTHORITY authority = {{0, 0, 0, 0, 0, sids[at].authority}};
		ULONG length = 0xeeee;
		int kind = 77;
		BOOLEAN member = 7, member_too = 7, capable = 7;
		InitializeSid(sid, &authority, sids[at].count);
		for (int part = 0; part < sids[at].count; ++part)
			*GetSidSubAuthority(sid, part) = sids[at].parts[part];
		LONG status = RtlLengthSidAsUnicodeString(sid, &length);
		note("sid %d", at);
		note(": %x", (UINT)status);
		note(" %d", (int)length);
		note(" capability %d", RtlIsCapabilitySid(sid));
		note(" package %d", RtlIsPackageSid(sid));
		status = RtlGetAppContainerSidType(sid, &kind);
		note(" type %x %d", (UINT)status, kind);
		status = RtlCheckTokenMembership(NULL, sid, &member);
		note(" member %x %d", (UINT)status, member);
		status = RtlCheckTokenMembershipEx(NULL, sid, 1, &member_too);
		note(" %x %d", (UINT)status, member_too);
		status = RtlCheckTokenMembershipEx(NULL, sid, 8, &member_too);
		note(" %x", (UINT)status);
		status = RtlCheckTokenCapability(NULL, sid, &capable);
		note(" capable %x %d\n", (UINT)status, capable);
	}
	BYTE list[256], owner[SECURITY_MAX_SID_SIZE];
	DWORD size = sizeof owner;
	InitializeAcl((ACL *)list, sizeof list, ACL_REVISION);
	note("owner %d", RtlOwnerAcesPresent((ACL *)list));
	CreateWellKnownSid(WinWorldSid, NULL, owner, &size);
	AddAccessAllowedAce((ACL *)list, ACL_REVISION, GENERIC_READ, owner);
	note(" %d", RtlOwnerAcesPresent((ACL *)list));
	size = sizeof owner;
	CreateWellKnownSid(WinCreatorOwnerRightsSid, NULL, owner, &size);
	AddAccessAllowedAceEx((ACL *)list, ACL_REVISION, INHERIT_ONLY_ACE | OBJECT_INHERIT_ACE, GENERIC_READ, owner);
	note(" %d", RtlOwnerAcesPresent((ACL *)list));
	AddAccessAllowedAce((ACL *)list, ACL_REVISION, GENERIC_READ, owner);
	note(" %d", RtlOwnerAcesPresent((ACL *)list));
	note(" %d", RtlOwnerAcesPresent(NULL));
	note("\n");
}

static void lists(void)
{
	NATIVE(void *, RtlInterlockedPushListSListEx, SLIST_HEADER *, SLIST_ENTRY *, SLIST_ENTRY *, ULONG)
	NATIVE(LONG, RtlQueryCriticalSectionOwner, HANDLE)
	NATIVE(ULONG, RtlGetCriticalSectionRecursionCount, CRITICAL_SECTION *)
	NATIVE(void, RtlConvertSRWLockExclusiveToShared, SRWLOCK *)
	NATIVE(void, RtlAcquireReleaseSRWLockExclusive, SRWLOCK *)
	NATIVE(ULONG, RtlMultipleAllocateHeap, HANDLE, ULONG, SIZE_T, ULONG, void **)
	NATIVE(ULONG, RtlMultipleFreeHeap, HANDLE, ULONG, ULONG, void **)
	NATIVE(ULONG, RtlGetSuiteMask, void)
	NATIVE(ULONG, RtlGetActiveConsoleId, void)
	NATIVE(BOOLEAN, RtlIsThreadWithinLoaderCallout, void)
	NATIVE(BOOLEAN, RtlAreLongPathsEnabled, void)
	NATIVE(BOOLEAN, RtlIsStateSeparationEnabled, void)
	NATIVE(BOOLEAN, RtlIsMultiUsersInSessionSku, void)
	NATIVE(BOOLEAN, RtlIsCurrentThreadAttachExempt, void)
	static __declspec(align(16)) SLIST_HEADER head;
	static __declspec(align(16)) SLIST_ENTRY entries[8];
	InitializeSListHead(&head);
	InterlockedPushEntrySList(&head, &entries[6]);
	entries[0].Next = &entries[1];
	entries[1].Next = &entries[2];
	void *before = RtlInterlockedPushListSListEx(&head, &entries[0], &entries[2], 3);
	note("pushed %d", before == &entries[6]);
	note(" depth %d", QueryDepthSList(&head));
	int order = 0;
	for (SLIST_ENTRY *entry; (entry = InterlockedPopEntrySList(&head));)
		order = order * 10 + (int)(entry - entries);
	note(" order %d", order);
	before = RtlInterlockedPushListSListEx(&head, &entries[3], &entries[3], 1);
	note(" %d", before != NULL);
	note(" %d", QueryDepthSList(&head));
	note("\n");
	CRITICAL_SECTION section;
	InitializeCriticalSection(&section);
	note("count %d", (int)RtlGetCriticalSectionRecursionCount(&section));
	EnterCriticalSection(&section);
	EnterCriticalSection(&section);
	note(" %d\n", (int)RtlGetCriticalSectionRecursionCount(&section));
	(void)RtlQueryCriticalSectionOwner;
	SRWLOCK lock = SRWLOCK_INIT;
	AcquireSRWLockExclusive(&lock);
	RtlConvertSRWLockExclusiveToShared(&lock);
	const BOOLEAN shared = TryAcquireSRWLockShared(&lock), exclusive = TryAcquireSRWLockExclusive(&lock);
	ReleaseSRWLockShared(&lock);
	ReleaseSRWLockShared(&lock);
	RtlAcquireReleaseSRWLockExclusive(&lock);
	note("lock %d", shared);
	note(" %d", exclusive);
	note(" %d", TryAcquireSRWLockExclusive(&lock));
	note("\n");
	void *blocks[5] = {0};
	const ULONG made = RtlMultipleAllocateHeap(GetProcessHeap(), HEAP_ZERO_MEMORY, 40, 5, blocks);
	int right = 0;
	for (int at = 0; at < 5; ++at)
		right += blocks[at] && HeapSize(GetProcessHeap(), 0, blocks[at]) == 40 && !*(int *)blocks[at];
	const ULONG freed = RtlMultipleFreeHeap(GetProcessHeap(), 0, 5, blocks);
	note("blocks %d %d %d\n", (int)made, right, (int)freed);
	OSVERSIONINFOEXW version = {sizeof version};
	GetVersionExW((OSVERSIONINFOW *)&version);
	note("suite %d", (RtlGetSuiteMask() & 0xffff) == version.wSuiteMask);
	note(" console %d", RtlGetActiveConsoleId() == WTSGetActiveConsoleSessionId());
	note("\n");
	note("callout %d", RtlIsThreadWithinLoaderCallout());
	note(" paths %d", RtlAreLongPathsEnabled());
	note(" apart %d", RtlIsStateSeparationEnabled());
	note(" many %d", RtlIsMultiUsersInSessionSku());
	note(" exempt %d", RtlIsCurrentThreadAttachExempt());
	note("\n");
}

typedef struct frame {
	struct frame *previous;
	void *context;
} frame;

static void frames(void)
{
	NATIVE(void, RtlPushFrame, frame *)
	NATIVE(void, RtlPopFrame, frame *)
	NATIVE(frame *, RtlGetFrame, void)
	NATIVE(LONG, RtlImageNtHeaderEx, ULONG, void *, ULONG64, IMAGE_NT_HEADERS **)
	NATIVE(BYTE *, RtlAddressInSectionTable, IMAGE_NT_HEADERS *, void *, ULONG)
	NATIVE(LONG, RtlIsApiSetImplemented, const char *)
	NATIVE(BOOLEAN, RtlIsZeroMemory, void *, SIZE_T)
	frame first = {NULL, (void *)1}, second = {NULL, (void *)2};
	note("frame %d", RtlGetFrame() != NULL);
	RtlPushFrame(&first);
	RtlPushFrame(&second);
	note(" %d", RtlGetFrame() == &second);
	note(" %d", second.previous == &first);
	RtlPopFrame(&second);
	note(" %d", RtlGetFrame() == &first);
	RtlPopFrame(&first);
	note(" %d\n", RtlGetFrame() != NULL);
	BYTE *const self = (BYTE *)GetModuleHandleW(NULL);
	IMAGE_NT_HEADERS *header = (void *)7;
	const IMAGE_NT_HEADERS *const own = (const IMAGE_NT_HEADERS *)(self + ((IMAGE_DOS_HEADER *)self)->e_lfanew);
	static const struct { ULONG flags; int wrong; ULONG64 size; } heads[] = {{0, 0, 0x1000}, {1, 0, 0}, {0, 0, 0}, {0, 0, 0x40}, {0, 1, 0x1000}, {2, 0, 0x1000}, {0, 2, 0x1000}, {1, 1, 0}};
	for (int at = 0; at < ARRAYSIZE(heads); ++at) {
		header = (void *)7;
		const LONG status = RtlImageNtHeaderEx(heads[at].flags, heads[at].wrong == 2 ? NULL : self + (heads[at].wrong ? 0x1000 : 0), heads[at].size, &header);
		note("header %d %d %x: %x %d\n", (int)heads[at].flags, heads[at].wrong, (int)heads[at].size, (UINT)status, header == own ? 1 : header == NULL ? 0 : 2);
	}
	const IMAGE_SECTION_HEADER *const section = IMAGE_FIRST_SECTION(own);
	const BYTE *const inside = RtlAddressInSectionTable((void *)own, self, section->VirtualAddress + 8);
	note("section %d", inside == self + section->PointerToRawData + 8);
	note(" %d", RtlAddressInSectionTable((void *)own, self, 8) == NULL);
	note("\n");
	static const char *const sets[] = {"api-ms-win-core-file-l1-1-0", "api-ms-win-core-file-l1-1-0.dll", "api-ms-win-core-nothing-l1-1-0", "kernel32", "", "ext-ms-win-ntuser-window-l1-1-0", "API-MS-WIN-CORE-FILE-L1-1-0", "api-ms-win-core-file-l1-2-9"};
	for (int at = 0; at < ARRAYSIZE(sets); ++at)
		{
			note("set \"%s", sets[at]);
			note("\" %x", (UINT)RtlIsApiSetImplemented(sets[at]));
			note("\n");
		}
}

void raven_entry(void)
{
	static void (*const parts[])(void) = {ethernet, addresses, bits, texts, identifiers, lists, frames};
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	ntdll = GetModuleHandleW(L"ntdll.dll");
	for (int at = 0; at < ARRAYSIZE(parts); ++at)
		parts[at]();
	measured_end();
}
