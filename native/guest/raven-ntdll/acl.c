/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: security identifiers, access control lists and their entries. */
#include "ntdll_private.h"
#include <sddl.h>

NATIVE(NTSTATUS) RtlInitializeSid(PSID sid, SID_IDENTIFIER_AUTHORITY *authority, UCHAR count)
{
	if (count > SID_MAX_SUB_AUTHORITIES)
		return STATUS_INVALID_PARAMETER;
	SID *self = sid;
	self->Revision = SID_REVISION;
	self->SubAuthorityCount = count;
	self->IdentifierAuthority = *authority;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlAllocateAndInitializeSid(SID_IDENTIFIER_AUTHORITY *authority, UCHAR count, ULONG a, ULONG b, ULONG c, ULONG d, ULONG e, ULONG f, ULONG g,
	ULONG h, PSID *sid)
{
	return done(AllocateAndInitializeSid(authority, count, a, b, c, d, e, f, g, h, sid));
}

NATIVE(void *) RtlFreeSid(PSID sid)
{
	return FreeSid(sid);
}

NATIVE(ULONG) RtlLengthRequiredSid(ULONG count)
{
	return offsetof(SID, SubAuthority) + count * sizeof(ULONG);
}

NATIVE(ULONG *) RtlSubAuthoritySid(PSID sid, ULONG index)
{
	return &((SID *)sid)->SubAuthority[index];
}

NATIVE(UCHAR *) RtlSubAuthorityCountSid(PSID sid)
{
	return &((SID *)sid)->SubAuthorityCount;
}

NATIVE(SID_IDENTIFIER_AUTHORITY *) RtlIdentifierAuthoritySid(PSID sid)
{
	return &((SID *)sid)->IdentifierAuthority;
}

/* Whether two identifiers differ in their last part at most. */
NATIVE(BOOL) EqualPrefixSid(PSID left, PSID right)
{
	const SID *a = left, *b = right;
	return a->SubAuthorityCount == b->SubAuthorityCount && !memcmp(&a->IdentifierAuthority, &b->IdentifierAuthority, sizeof a->IdentifierAuthority) &&
		(a->SubAuthorityCount < 2 || !memcmp(a->SubAuthority, b->SubAuthority, (a->SubAuthorityCount - 1) * sizeof(ULONG)));
}

NATIVE(BOOLEAN) RtlEqualPrefixSid(PSID left, PSID right)
{
	return (BOOLEAN)EqualPrefixSid(left, right);
}

NATIVE(NTSTATUS) RtlConvertSidToUnicodeString(UNICODE_STRING *text, PSID sid, BOOLEAN make)
{
	WCHAR *name;
	NTSTATUS status = STATUS_SUCCESS;
	if (!ConvertSidToStringSidW(sid, &name))
		return STATUS_INVALID_SID;
	const USHORT size = (USHORT)(lstrlenW(name) * sizeof(WCHAR));
	if (make) {
		if (!RtlCreateUnicodeString(text, name))
			status = STATUS_NO_MEMORY;
	} else if (size > text->MaximumLength) {
		status = STATUS_BUFFER_OVERFLOW;
	} else {
		text->Length = size;
		CopyMemory(text->Buffer, name, size + (size + sizeof(WCHAR) <= text->MaximumLength ? sizeof(WCHAR) : 0));
	}
	LocalFree(name);
	return status;
}

NATIVE(BOOLEAN) RtlEqualLuid(const LUID *left, const LUID *right)
{
	return left->LowPart == right->LowPart && left->HighPart == right->HighPart;
}

NATIVE(void) RtlCopyLuid(LUID *target, const LUID *source)
{
	*target = *source;
}

NATIVE(void) RtlCopyLuidAndAttributesArray(ULONG count, const LUID_AND_ATTRIBUTES *source, LUID_AND_ATTRIBUTES *target)
{
	CopyMemory(target, source, count * sizeof *source);
}

NATIVE(BOOL) AreAllAccessesGranted(DWORD granted, DWORD desired) { return (granted & desired) == desired; }
NATIVE(BOOLEAN) RtlAreAllAccessesGranted(DWORD granted, DWORD desired) { return (granted & desired) == desired; }
NATIVE(BOOLEAN) RtlAreAnyAccessesGranted(DWORD granted, DWORD desired) { return (granted & desired) != 0; }

NATIVE(void) RtlMapGenericMask(DWORD *mask, const GENERIC_MAPPING *mapping)
{
	MapGenericMask(mask, (GENERIC_MAPPING *)mapping);
}

NATIVE(NTSTATUS) RtlCreateAcl(ACL *acl, DWORD size, DWORD revision)
{
	if (size < sizeof(ACL))
		return STATUS_BUFFER_TOO_SMALL;
	if (revision < MIN_ACL_REVISION || revision > MAX_ACL_REVISION || size > 0xffff)
		return STATUS_INVALID_PARAMETER;
	*acl = (ACL){.AclRevision = (BYTE)revision, .AclSize = (WORD)(size & ~3U)};
	return STATUS_SUCCESS;
}

NATIVE(BOOLEAN) RtlValidAcl(ACL *acl)
{
	return (BOOLEAN)IsValidAcl(acl);
}

/* The place after the last entry; none, with success, when the entries fill the list, and failure when they pass its end. */
NATIVE(BOOLEAN) RtlFirstFreeAce(ACL *acl, void **place)
{
	BYTE *at = (BYTE *)(acl + 1), *const end = (BYTE *)acl + acl->AclSize;
	*place = NULL;
	for (WORD index = 0; index < acl->AceCount; ++index) {
		if (at + sizeof(ACE_HEADER) > end)
			return FALSE;
		at += ((ACE_HEADER *)at)->AceSize;
	}
	if (at < end)
		*place = at;
	return at <= end;
}

NATIVE(BOOL) FindFirstFreeAce(ACL *acl, void **place)
{
	return RtlFirstFreeAce(acl, place);
}

/* One entry at the end of a list: its type and flags, the rights, the object types an object entry names, and whom it is about. */
static NTSTATUS add_entry(ACL *acl, DWORD revision, BYTE type, DWORD flags, DWORD mask, const GUID *object, const GUID *inherited, PSID sid)
{
	void *place;
	if (!sid || !IsValidSid(sid))
		return STATUS_INVALID_SID;
	if (revision > MAX_ACL_REVISION || acl->AclRevision > MAX_ACL_REVISION)
		return STATUS_REVISION_MISMATCH;
	if (!RtlFirstFreeAce(acl, &place))
		return STATUS_INVALID_ACL;
	const BOOL about_object = type >= ACCESS_ALLOWED_OBJECT_ACE_TYPE && type <= SYSTEM_AUDIT_OBJECT_ACE_TYPE;
	const DWORD length = GetLengthSid(sid);
	const DWORD size = sizeof(ACE_HEADER) + sizeof(DWORD) + (about_object ? sizeof(DWORD) + (object ? sizeof *object : 0) + (inherited ? sizeof *inherited : 0) : 0) + length;
	if (!place || (BYTE *)place + size > (BYTE *)acl + acl->AclSize)
		return STATUS_ALLOTTED_SPACE_EXCEEDED;
	*(ACE_HEADER *)place = (ACE_HEADER){type, (BYTE)flags, (WORD)size};
	DWORD *words = (DWORD *)((ACE_HEADER *)place + 1);
	*words++ = mask;
	if (about_object) {
		*words++ = (object ? ACE_OBJECT_TYPE_PRESENT : 0) | (inherited ? ACE_INHERITED_OBJECT_TYPE_PRESENT : 0);
		for (int index = 0; index < 2; ++index) {
			const GUID *guid = index ? inherited : object;
			if (guid) {
				CopyMemory(words, guid, sizeof *guid);
				words += sizeof *guid / sizeof *words;
			}
		}
	}
	CopySid(length, words, sid);
	acl->AclRevision = (BYTE)max(acl->AclRevision, revision);
	++acl->AceCount;
	return STATUS_SUCCESS;
}

static BOOL worked(NTSTATUS status)
{
	if (status == STATUS_ALLOTTED_SPACE_EXCEEDED)
		SetLastError(ERROR_ALLOTTED_SPACE_EXCEEDED);
	else if (!NT_SUCCESS(status))
		SetLastError(status == STATUS_INVALID_SID ? ERROR_INVALID_SID : status == STATUS_INVALID_ACL ? ERROR_INVALID_ACL : ERROR_REVISION_MISMATCH);
	return NT_SUCCESS(status);
}

static DWORD audited(DWORD flags, BOOL success, BOOL failure)
{
	return flags | (success ? SUCCESSFUL_ACCESS_ACE_FLAG : 0) | (failure ? FAILED_ACCESS_ACE_FLAG : 0);
}

NATIVE(NTSTATUS) RtlAddAccessAllowedAceEx(ACL *acl, DWORD revision, DWORD flags, DWORD mask, PSID sid)
{
	return add_entry(acl, revision, ACCESS_ALLOWED_ACE_TYPE, flags, mask, NULL, NULL, sid);
}

NATIVE(NTSTATUS) RtlAddAccessAllowedAce(ACL *acl, DWORD revision, DWORD mask, PSID sid)
{
	return RtlAddAccessAllowedAceEx(acl, revision, 0, mask, sid);
}

NATIVE(NTSTATUS) RtlAddAccessDeniedAceEx(ACL *acl, DWORD revision, DWORD flags, DWORD mask, PSID sid)
{
	return add_entry(acl, revision, ACCESS_DENIED_ACE_TYPE, flags, mask, NULL, NULL, sid);
}

NATIVE(NTSTATUS) RtlAddAccessDeniedAce(ACL *acl, DWORD revision, DWORD mask, PSID sid)
{
	return RtlAddAccessDeniedAceEx(acl, revision, 0, mask, sid);
}

NATIVE(NTSTATUS) RtlAddAuditAccessAceEx(ACL *acl, DWORD revision, DWORD flags, DWORD mask, PSID sid, BOOLEAN success, BOOLEAN failure)
{
	return add_entry(acl, revision, SYSTEM_AUDIT_ACE_TYPE, audited(flags, success, failure), mask, NULL, NULL, sid);
}

NATIVE(NTSTATUS) RtlAddAuditAccessAce(ACL *acl, DWORD revision, DWORD mask, PSID sid, BOOLEAN success, BOOLEAN failure)
{
	return RtlAddAuditAccessAceEx(acl, revision, 0, mask, sid, success, failure);
}

NATIVE(NTSTATUS) RtlAddAccessAllowedObjectAce(ACL *acl, DWORD revision, DWORD flags, DWORD mask, GUID *object, GUID *inherited, PSID sid)
{
	return add_entry(acl, revision, ACCESS_ALLOWED_OBJECT_ACE_TYPE, flags, mask, object, inherited, sid);
}

NATIVE(NTSTATUS) RtlAddAccessDeniedObjectAce(ACL *acl, DWORD revision, DWORD flags, DWORD mask, GUID *object, GUID *inherited, PSID sid)
{
	return add_entry(acl, revision, ACCESS_DENIED_OBJECT_ACE_TYPE, flags, mask, object, inherited, sid);
}

NATIVE(NTSTATUS) RtlAddAuditAccessObjectAce(ACL *acl, DWORD revision, DWORD flags, DWORD mask, GUID *object, GUID *inherited, PSID sid, BOOLEAN success,
	BOOLEAN failure)
{
	return add_entry(acl, revision, SYSTEM_AUDIT_OBJECT_ACE_TYPE, audited(flags, success, failure), mask, object, inherited, sid);
}

NATIVE(NTSTATUS) RtlAddMandatoryAce(ACL *acl, DWORD revision, DWORD flags, DWORD policy, DWORD type, PSID sid)
{
	if (type != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
		return STATUS_INVALID_PARAMETER;
	return add_entry(acl, revision, SYSTEM_MANDATORY_LABEL_ACE_TYPE, flags, policy, NULL, NULL, sid);
}

/* The same entries for advapi32.dll, which reports through the last error. */
NATIVE(BOOL) AddAuditAccessAce(ACL *acl, DWORD revision, DWORD mask, PSID sid, BOOL success, BOOL failure)
{
	return worked(add_entry(acl, revision, SYSTEM_AUDIT_ACE_TYPE, audited(0, success, failure), mask, NULL, NULL, sid));
}

NATIVE(BOOL) AddAuditAccessAceEx(ACL *acl, DWORD revision, DWORD flags, DWORD mask, PSID sid, BOOL success, BOOL failure)
{
	return worked(add_entry(acl, revision, SYSTEM_AUDIT_ACE_TYPE, audited(flags, success, failure), mask, NULL, NULL, sid));
}

NATIVE(BOOL) AddAccessAllowedObjectAce(ACL *acl, DWORD revision, DWORD flags, DWORD mask, GUID *object, GUID *inherited, PSID sid)
{
	return worked(RtlAddAccessAllowedObjectAce(acl, revision, flags, mask, object, inherited, sid));
}

NATIVE(BOOL) AddAccessDeniedObjectAce(ACL *acl, DWORD revision, DWORD flags, DWORD mask, GUID *object, GUID *inherited, PSID sid)
{
	return worked(RtlAddAccessDeniedObjectAce(acl, revision, flags, mask, object, inherited, sid));
}

NATIVE(BOOL) AddAuditAccessObjectAce(ACL *acl, DWORD revision, DWORD flags, DWORD mask, GUID *object, GUID *inherited, PSID sid, BOOL success, BOOL failure)
{
	return worked(add_entry(acl, revision, SYSTEM_AUDIT_OBJECT_ACE_TYPE, audited(flags, success, failure), mask, object, inherited, sid));
}

NATIVE(NTSTATUS) RtlAddAce(ACL *acl, DWORD revision, DWORD place, ACE_HEADER *entries, DWORD size)
{
	return done(AddAce(acl, revision, place, entries, size));
}

NATIVE(NTSTATUS) RtlDeleteAce(ACL *acl, DWORD place) { return done(DeleteAce(acl, place)); }
NATIVE(NTSTATUS) RtlGetAce(const ACL *acl, DWORD place, void **entry) { return done(GetAce((ACL *)acl, place, entry)); }

NATIVE(NTSTATUS) RtlQueryInformationAcl(ACL *acl, void *information, DWORD size, ACL_INFORMATION_CLASS kind)
{
	return done(GetAclInformation(acl, information, size, kind));
}
