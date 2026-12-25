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
