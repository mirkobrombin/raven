/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Rarely used services: trustees and access checks over object types, network names and broadcasts. */
#define COBJMACROS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#include <aclapi.h>
#include <iphlpapi.h>
#include <sddl.h>
#include "measured_lines.h"
#include "rare_services_answers.inc"

static const GUID object_type = {0x11111111, 1, 1, {1}}, inherited_type = {0x22222222, 2, 2, {2}}, property_type = {0x33333333, 3, 3, {3}}, no_type;

static void trustee(const char *name, const TRUSTEE_W *made)
{
	note("%s", name);
	note(" multiple %d %d", made->pMultipleTrustee != NULL, made->MultipleTrusteeOperation);
	note(" form %d type %d", made->TrusteeForm, made->TrusteeType);
	note(" told %d %d", GetTrusteeFormW((TRUSTEE_W *)made), GetTrusteeTypeW((TRUSTEE_W *)made));
	note(" same %d", GetTrusteeNameW((TRUSTEE_W *)made) == made->ptstrName);
	note(" name %d\n", made->ptstrName != NULL);
}

static void trustees(void)
{
	TRUSTEE_W made;
	OBJECTS_AND_NAME_W names;
	OBJECTS_AND_SID sids;
	EXPLICIT_ACCESS_W access;
	BYTE sid[SECURITY_MAX_SID_SIZE];
	DWORD size = sizeof(sid);
	CreateWellKnownSid(WinWorldSid, NULL, sid, &size);
	FillMemory(&made, sizeof(made), 0xaa);
	BuildTrusteeWithNameW(&made, (WCHAR *)L"Everyone");
	trustee("name", &made);
	BuildTrusteeWithSidW(&made, sid);
	trustee("sid", &made);
	FillMemory(&names, sizeof(names), 0xaa);
	BuildTrusteeWithObjectsAndNameW(&made, &names, SE_DS_OBJECT, (WCHAR *)L"kind", NULL, (WCHAR *)L"Everyone");
	trustee("objects and name", &made);
	note(" present %x type %d", (int)names.ObjectsPresent, names.ObjectType);
	note(" [%S] %d [%S]\n", names.ObjectTypeName, names.InheritedObjectTypeName != NULL, names.ptstrName);
	FillMemory(&sids, sizeof(sids), 0xaa);
	BuildTrusteeWithObjectsAndSidW(&made, &sids, (GUID *)&object_type, NULL, sid);
	trustee("objects and sid", &made);
	note(" present %x", (int)sids.ObjectsPresent);
	note(" %d %d", IsEqualGUID(&sids.ObjectTypeGuid, &object_type), IsEqualGUID(&sids.InheritedObjectTypeGuid, &no_type));
	note(" %d\n", sids.pSid == (SID *)sid);
	BuildTrusteeWithObjectsAndSidW(&made, &sids, NULL, (GUID *)&inherited_type, NULL);
	note("inherited %x %d\n", (int)sids.ObjectsPresent, IsEqualGUID(&sids.InheritedObjectTypeGuid, &inherited_type));
	FillMemory(&access, sizeof(access), 0xaa);
	BuildExplicitAccessWithNameW(&access, (WCHAR *)L"Everyone", GENERIC_READ, GRANT_ACCESS, SUB_CONTAINERS_AND_OBJECTS_INHERIT);
	note("access %x mode %d", (int)access.grfAccessPermissions, access.grfAccessMode);
	note(" inherits %x\n", (int)access.grfInheritance);
	trustee("access", &access.Trustee);
	/* A descriptor's parts by one call. */
	PSECURITY_DESCRIPTOR descriptor = NULL;
	TRUSTEE_W *owner = NULL, *group = NULL;
	EXPLICIT_ACCESS_W *entries = NULL, *audits = NULL;
	ULONG count = 77, audit_count = 77;
	ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:SYG:BAD:(A;;GR;;;WD)(D;OICI;GW;;;BG)", SDDL_REVISION_1, &descriptor, NULL);
	note("parts %x", (int)LookupSecurityDescriptorPartsW(&owner, &group, &count, &entries, &audit_count, &audits, descriptor));
	note(" %u %u", (UINT)count, (UINT)audit_count);
	note(" %d %d\n", owner != NULL, group != NULL);
	if (owner)
		note(" owner form %d type %d\n", owner->TrusteeForm, owner->TrusteeType);
	for (ULONG index = 0; index < count && entries; ++index) {
		note(" entry %x mode %d", (int)entries[index].grfAccessPermissions, entries[index].grfAccessMode);
		note(" inherits %x form %d\n", (int)entries[index].grfInheritance, entries[index].Trustee.TrusteeForm);
	}
}

static void checks(void)
{
	static GENERIC_MAPPING mapping = {1, 2, 4, 0x1f};
	HANDLE process = NULL, token = NULL;
	PSECURITY_DESCRIPTOR descriptor = NULL;
	BYTE privileges[256];
	DWORD size = sizeof(privileges), granted = 77, grants[3] = {77, 77, 77}, statuses[3] = {77, 77, 77};
	BOOL status = 77, closing = 77;
	OBJECT_TYPE_LIST types[3] = {{ACCESS_OBJECT_GUID, 0, (GUID *)&object_type}, {ACCESS_PROPERTY_SET_GUID, 0, (GUID *)&inherited_type}, {ACCESS_PROPERTY_GUID, 0, (GUID *)&property_type}};
	OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &process);
	DuplicateToken(process, SecurityImpersonation, &token);
	/* One property may be written, all may be read. */
	note("descriptor %d\n", ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:SYG:SYD:(OA;;0x2;33333333-0003-0003-0300-000000000000;;WD)(A;;0x1;;;WD)", SDDL_REVISION_1, &descriptor, NULL));
	for (int which = 0; which < 4; ++which) {
		static const DWORD wanted[] = {1, 2, 3, MAXIMUM_ALLOWED};
		size = sizeof(privileges);
		SetLastError(77);
		note("by type %x: %d", (int)wanted[which], AccessCheckByType(descriptor, NULL, token, wanted[which], types, 3, &mapping, (PRIVILEGE_SET *)privileges, &size, &granted, &status));
		note(" granted %x status %d", (int)granted, status);
		note(" error %d\n", status ? 0 : (int)GetLastError());
		size = sizeof(privileges);
		note(" list %d", AccessCheckByTypeResultList(descriptor, NULL, token, wanted[which], types, 3, &mapping, (PRIVILEGE_SET *)privileges, &size, grants, statuses));
		for (int item = 0; item < 3; ++item)
			note(" %x:%d", (int)grants[item], (int)statuses[item]);
		note("\n");
	}
	types[1].Level = 3;
	SetLastError(77);
	note("levels %d", AccessCheckByType(descriptor, NULL, token, 1, types, 3, &mapping, (PRIVILEGE_SET *)privileges, &size, &granted, &status));
	note(" error %d\n", (int)GetLastError());
	SetLastError(77);
	note("audit %d", AccessCheckAndAuditAlarmW(L"Tests", NULL, (WCHAR *)L"Kind", (WCHAR *)L"thing", descriptor, 1, &mapping, FALSE, &granted, &status, &closing));
	note(" error %d\n", (int)GetLastError());
	SetLastError(77);
	note("open %d", ObjectOpenAuditAlarmW(L"Tests", NULL, (WCHAR *)L"Kind", (WCHAR *)L"thing", descriptor, token, 1, 1, NULL, FALSE, TRUE, &closing));
	note(" error %d\n", (int)GetLastError());
	SetLastError(77);
	note("close %d", ObjectCloseAuditAlarmW(L"Tests", NULL, TRUE));
	note(" error %d\n", (int)GetLastError());
}

/* The network names iphlpapi reads. */
typedef struct {
	int format;
	union {
		struct { WCHAR address[256], port[6]; } named;
		SOCKADDR_IN v4;
		struct sockaddr_in6 v6;
		BYTE room[600];
	};
} network_address;

static void names(void)
{
	static const WCHAR *const texts[] = {L"192.168.1.20", L"192.168.1.20:80", L"192.168.1.0/24", L"192.168.1.1/24", L"192.168.1.20/33", L"2001:db8::1", L"[2001:db8::1]:443", L"2001:db8::/32",
		L"example.com", L"example.com:8080", L"example", L"bad name", L"", L"1.2.3", L"10.0.0.1:70000"};
	static const DWORD kinds[] = {0x1, 0x2, 0x4, 0x8, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0xffff};
	DWORD (WINAPI *parse)(const WCHAR *, DWORD, network_address *, USHORT *, BYTE *) = (void *)GetProcAddress(LoadLibraryW(L"iphlpapi.dll"), "ParseNetworkString");
	for (int text = 0; text < ARRAYSIZE(texts); ++text) {
		note("[%S]", texts[text]);
		for (int kind = 0; kind < ARRAYSIZE(kinds); ++kind) {
			network_address address;
			USHORT port = 7777;
			BYTE prefix = 77;
			FillMemory(&address, sizeof(address), 0);
			const DWORD result = parse(texts[text], kinds[kind], &address, &port, &prefix);
			note(" %d", (int)result);
			if (result)
				continue;
			note(":%d", address.format);
			note(",%d,%d", port, prefix);
			if (address.format == 2)
				note(",%x", (int)address.v4.sin_addr.s_addr);
		}
		note("\n");
	}
	note("null %d\n", (int)parse(NULL, 0xffff, NULL, NULL, NULL));
}

static UINT asked;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM first, LPARAM second)
{
	if (asked && message == asked) {
		note("  got %d %d", (int)first, (int)second);
		note(" in %d\n", InSendMessage());
		return first == 9 ? BROADCAST_QUERY_DENY : TRUE;
	}
	return DefWindowProcW(window, message, first, second);
}

static void broadcast(const char *name, DWORD flags, DWORD recipients, WPARAM first)
{
	MSG message;
	DWORD left = recipients;
	SetLastError(77);
	note("%s:\n", name);
	const long answer = BroadcastSystemMessageW(flags, &left, asked, first, 2);
	note(" %d", (int)answer);
	note(" error %d\n", answer ? 0 : (int)GetLastError());
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);
}

static void broadcasts(void)
{
	WNDCLASSW class = {.lpfnWndProc = procedure, .lpszClassName = L"RareServices"};
	RegisterClassW(&class);
	HWND const window = CreateWindowExW(0, L"RareServices", L"", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
	asked = RegisterWindowMessageW(L"RareServicesBroadcast");
	broadcast("no such component", BSF_POSTMESSAGE, 0x40, 1);
	broadcast("no such flag", 0x80000000, BSM_APPLICATIONS, 1);
	broadcast("posted", BSF_POSTMESSAGE, BSM_APPLICATIONS, 1);
	broadcast("sent", BSF_NOHANG | BSF_FORCEIFHUNG, BSM_APPLICATIONS, 3);
	broadcast("not to us", BSF_NOHANG | BSF_FORCEIFHUNG | BSF_IGNORECURRENTTASK, BSM_APPLICATIONS, 4);
	broadcast("denied", BSF_QUERY | BSF_NOHANG | BSF_FORCEIFHUNG, BSM_APPLICATIONS, 9);
	broadcast("drivers", BSF_POSTMESSAGE, BSM_NETDRIVER, 5);
	DestroyWindow(window);
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	WSADATA data;
	WSAStartup(MAKEWORD(2, 2), &data);
	trustees();
	checks();
	names();
	CoInitialize(NULL);
	broadcasts();
	measured_end();
	return 0;
}
