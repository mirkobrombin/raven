/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: security descriptors, privileges and access tokens. */
#include "ntdll_private.h"

NATIVE(NTSTATUS) RtlCreateSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, DWORD revision)
{
	return done(InitializeSecurityDescriptor(descriptor, revision));
}

NATIVE(BOOLEAN) RtlValidSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor)
{
	return (BOOLEAN)IsValidSecurityDescriptor(descriptor);
}

NATIVE(ULONG) RtlLengthSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor)
{
	return GetSecurityDescriptorLength(descriptor);
}

/* Whether a self-relative descriptor lies within `length` bytes and has the parts asked for. */
NATIVE(BOOLEAN) RtlValidRelativeSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, ULONG length, SECURITY_INFORMATION wanted)
{
	const SECURITY_DESCRIPTOR_RELATIVE *self = descriptor;
	if (length < sizeof *self || self->Revision != SECURITY_DESCRIPTOR_REVISION || !(self->Control & SE_SELF_RELATIVE) || self->Owner >= length ||
		self->Group >= length || self->Sacl >= length || self->Dacl >= length || GetSecurityDescriptorLength(descriptor) > length)
		return FALSE;
	return IsValidSecurityDescriptor(descriptor) && (!(wanted & OWNER_SECURITY_INFORMATION) || self->Owner) &&
		(!(wanted & GROUP_SECURITY_INFORMATION) || self->Group) && (!(wanted & DACL_SECURITY_INFORMATION) || (self->Control & SE_DACL_PRESENT)) &&
		(!(wanted & SACL_SECURITY_INFORMATION) || (self->Control & SE_SACL_PRESENT));
}

/* The native calls answer flags of one byte where the Win32 ones answer whole words. */
NATIVE(NTSTATUS) RtlGetDaclSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, BOOLEAN *present, ACL **acl, BOOLEAN *defaulted)
{
	BOOL has = FALSE, standard = FALSE;
	const NTSTATUS status = done(GetSecurityDescriptorDacl(descriptor, &has, acl, &standard));
	*present = (BOOLEAN)has;
	*defaulted = (BOOLEAN)standard;
	return status;
}

NATIVE(NTSTATUS) RtlGetSaclSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, BOOLEAN *present, ACL **acl, BOOLEAN *defaulted)
{
	BOOL has = FALSE, standard = FALSE;
	const NTSTATUS status = done(GetSecurityDescriptorSacl(descriptor, &has, acl, &standard));
	*present = (BOOLEAN)has;
	*defaulted = (BOOLEAN)standard;
	return status;
}

NATIVE(NTSTATUS) RtlSetDaclSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, BOOLEAN present, ACL *acl, BOOLEAN defaulted)
{
	return done(SetSecurityDescriptorDacl(descriptor, present, acl, defaulted));
}

NATIVE(NTSTATUS) RtlSetSaclSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, BOOLEAN present, ACL *acl, BOOLEAN defaulted)
{
	return done(SetSecurityDescriptorSacl(descriptor, present, acl, defaulted));
}

NATIVE(NTSTATUS) RtlGetOwnerSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, PSID *owner, BOOLEAN *defaulted)
{
	BOOL standard = FALSE;
	const NTSTATUS status = done(GetSecurityDescriptorOwner(descriptor, owner, &standard));
	*defaulted = (BOOLEAN)standard;
	return status;
}

NATIVE(NTSTATUS) RtlGetGroupSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, PSID *group, BOOLEAN *defaulted)
{
	BOOL standard = FALSE;
	const NTSTATUS status = done(GetSecurityDescriptorGroup(descriptor, group, &standard));
	*defaulted = (BOOLEAN)standard;
	return status;
}

NATIVE(NTSTATUS) RtlSetOwnerSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, PSID owner, BOOLEAN defaulted)
{
	return done(SetSecurityDescriptorOwner(descriptor, owner, defaulted));
}

NATIVE(NTSTATUS) RtlSetGroupSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, PSID group, BOOLEAN defaulted)
{
	return done(SetSecurityDescriptorGroup(descriptor, group, defaulted));
}

NATIVE(NTSTATUS) RtlGetControlSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, SECURITY_DESCRIPTOR_CONTROL *control, DWORD *revision)
{
	return done(GetSecurityDescriptorControl(descriptor, control, revision));
}

NATIVE(NTSTATUS) RtlSetControlSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor, SECURITY_DESCRIPTOR_CONTROL which, SECURITY_DESCRIPTOR_CONTROL value)
{
	return done(SetSecurityDescriptorControl(descriptor, which, value));
}

NATIVE(NTSTATUS) RtlMakeSelfRelativeSD(PSECURITY_DESCRIPTOR source, PSECURITY_DESCRIPTOR target, DWORD *size)
{
	return done(MakeSelfRelativeSD(source, target, size));
}

NATIVE(NTSTATUS) RtlAbsoluteToSelfRelativeSD(PSECURITY_DESCRIPTOR source, PSECURITY_DESCRIPTOR target, DWORD *size)
{
	SECURITY_DESCRIPTOR_CONTROL control;
	DWORD revision;
	if (GetSecurityDescriptorControl(source, &control, &revision) && (control & SE_SELF_RELATIVE))
		return STATUS_BAD_DESCRIPTOR_FORMAT;
	return RtlMakeSelfRelativeSD(source, target, size);
}

NATIVE(NTSTATUS) RtlSelfRelativeToAbsoluteSD(PSECURITY_DESCRIPTOR source, PSECURITY_DESCRIPTOR target, DWORD *size, ACL *dacl, DWORD *dacl_size, ACL *sacl,
	DWORD *sacl_size, PSID owner, DWORD *owner_size, PSID group, DWORD *group_size)
{
	return done(MakeAbsoluteSD(source, target, size, dacl, dacl_size, sacl, sacl_size, owner, owner_size, group, group_size));
}

NATIVE(NTSTATUS) RtlNewSecurityObject(PSECURITY_DESCRIPTOR parent, PSECURITY_DESCRIPTOR creator, PSECURITY_DESCRIPTOR *made, BOOLEAN container, HANDLE token,
	GENERIC_MAPPING *mapping)
{
	return done(CreatePrivateObjectSecurity(parent, creator, made, container, token, mapping));
}

NATIVE(NTSTATUS) RtlNewSecurityObjectEx(PSECURITY_DESCRIPTOR parent, PSECURITY_DESCRIPTOR creator, PSECURITY_DESCRIPTOR *made, GUID *type, BOOLEAN container,
	ULONG flags, HANDLE token, GENERIC_MAPPING *mapping)
{
	return done(CreatePrivateObjectSecurityEx(parent, creator, made, type, container, flags, token, mapping));
}

NATIVE(NTSTATUS) RtlDeleteSecurityObject(PSECURITY_DESCRIPTOR *descriptor)
{
	return done(DestroyPrivateObjectSecurity(descriptor));
}

NATIVE(NTSTATUS) RtlImpersonateSelf(SECURITY_IMPERSONATION_LEVEL level)
{
	return done(ImpersonateSelf(level));
}

/* One privilege of the process, or of the thread that impersonates, turned on or off; `*before` tells how it was. */
NATIVE(NTSTATUS) RtlAdjustPrivilege(ULONG privilege, BOOLEAN enable, BOOLEAN thread, BOOLEAN *before)
{
	TOKEN_PRIVILEGES wanted = {1, {{{privilege, 0}, enable ? SE_PRIVILEGE_ENABLED : 0}}}, old = {0};
	DWORD size = sizeof old;
	HANDLE token;
	if (!(thread ? OpenThreadToken(GetCurrentThread(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, FALSE, &token) :
		OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)))
		return last_status();
	SetLastError(ERROR_SUCCESS);
	const BOOL worked = AdjustTokenPrivileges(token, FALSE, &wanted, sizeof old, &old, &size);
	const DWORD error = GetLastError();
	CloseHandle(token);
	if (!worked)
		return status_of(error);
	if (error == ERROR_NOT_ALL_ASSIGNED)
		return STATUS_PRIVILEGE_NOT_HELD;
	/* A privilege that did not change is not among the old ones. */
	if (before)
		*before = old.PrivilegeCount ? (old.Privileges[0].Attributes & SE_PRIVILEGE_ENABLED) != 0 : enable;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) NtAccessCheck(PSECURITY_DESCRIPTOR descriptor, HANDLE token, ACCESS_MASK wanted, GENERIC_MAPPING *mapping, PRIVILEGE_SET *privileges,
	ULONG *size, ULONG *granted, NTSTATUS *answer)
{
	BOOL allowed = FALSE;
	if (!AccessCheck(descriptor, token, wanted, mapping, privileges, size, granted, &allowed))
		return last_status();
	*answer = allowed ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
	return STATUS_SUCCESS;
}

/* Marks each privilege asked for that the token has switched on, and says whether all of them are, or one where one is enough. */
NATIVE(BOOL) PrivilegeCheck(HANDLE token, PRIVILEGE_SET *wanted, BOOL *held)
{
	DWORD size = 0, found = 0;
	GetTokenInformation(token, TokenPrivileges, NULL, 0, &size);
	TOKEN_PRIVILEGES *own = size ? allocate(size) : NULL;
	if (!own || !GetTokenInformation(token, TokenPrivileges, own, size, &size)) {
		release(own);
		return FALSE;
	}
	for (DWORD index = 0; index < wanted->PrivilegeCount; ++index) {
		LUID_AND_ATTRIBUTES *privilege = &wanted->Privilege[index];
		for (DWORD place = 0; place < own->PrivilegeCount; ++place) {
			const LUID_AND_ATTRIBUTES *there = &own->Privileges[place];
			if (there->Luid.LowPart != privilege->Luid.LowPart || there->Luid.HighPart != privilege->Luid.HighPart || !(there->Attributes & SE_PRIVILEGE_ENABLED))
				continue;
			privilege->Attributes |= SE_PRIVILEGE_USED_FOR_ACCESS;
			++found;
			break;
		}
	}
	release(own);
	*held = wanted->Control & PRIVILEGE_SET_ALL_NECESSARY ? found == wanted->PrivilegeCount : found != 0;
	return TRUE;
}

NATIVE(NTSTATUS) NtPrivilegeCheck(HANDLE token, PRIVILEGE_SET *privileges, BOOLEAN *held)
{
	BOOL all = FALSE;
	const NTSTATUS status = done(PrivilegeCheck(token, privileges, &all));
	*held = (BOOLEAN)all;
	return status;
}

NATIVE(NTSTATUS) NtDuplicateToken(HANDLE token, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, BOOLEAN effective, TOKEN_TYPE type, HANDLE *copy)
{
	const SECURITY_QUALITY_OF_SERVICE *quality = attributes ? attributes->SecurityQualityOfService : NULL;
	SECURITY_ATTRIBUTES security = {sizeof security, attributes ? attributes->SecurityDescriptor : NULL,
		attributes && (attributes->Attributes & 2)};
	return done(DuplicateTokenEx(token, access, &security, quality ? quality->ImpersonationLevel : SecurityAnonymous, type, copy));
}

NATIVE(NTSTATUS) NtFilterToken(HANDLE token, ULONG flags, TOKEN_GROUPS *disabled, TOKEN_PRIVILEGES *deleted, TOKEN_GROUPS *restricted, HANDLE *made)
{
	return done(CreateRestrictedToken(token, flags, disabled ? disabled->GroupCount : 0, disabled ? disabled->Groups : NULL,
		deleted ? deleted->PrivilegeCount : 0, deleted ? deleted->Privileges : NULL, restricted ? restricted->GroupCount : 0,
		restricted ? restricted->Groups : NULL, made));
}

NATIVE(NTSTATUS) NtSetInformationToken(HANDLE token, TOKEN_INFORMATION_CLASS kind, void *information, ULONG size)
{
	return done(SetTokenInformation(token, kind, information, size));
}

/* The programs here run as the user they belong to, who makes no tokens, loads no drivers and does not stop the machine this way. */
NATIVE(NTSTATUS) NtCreateToken(HANDLE *token, ACCESS_MASK access, OBJECT_ATTRIBUTES *attributes, TOKEN_TYPE type, LUID *id, LARGE_INTEGER *expiration,
	TOKEN_USER *user, TOKEN_GROUPS *groups, TOKEN_PRIVILEGES *privileges, TOKEN_OWNER *owner, TOKEN_PRIMARY_GROUP *group, TOKEN_DEFAULT_DACL *dacl,
	TOKEN_SOURCE *source)
{
	return STATUS_PRIVILEGE_NOT_HELD;
}

NATIVE(NTSTATUS) NtLoadDriver(const UNICODE_STRING *service) { return STATUS_PRIVILEGE_NOT_HELD; }
NATIVE(NTSTATUS) NtUnloadDriver(const UNICODE_STRING *service) { return STATUS_PRIVILEGE_NOT_HELD; }
NATIVE(NTSTATUS) NtShutdownSystem(ULONG action) { return STATUS_PRIVILEGE_NOT_HELD; }
NATIVE(NTSTATUS) NtSetSystemTime(const LARGE_INTEGER *time, LARGE_INTEGER *before) { return STATUS_PRIVILEGE_NOT_HELD; }

#ifndef STATUS_NOT_APPCONTAINER
#define STATUS_NOT_APPCONTAINER ((NTSTATUS)0xc000a200)
#endif

#define APP_PACKAGE_AUTHORITY 15
#define PACKAGE_BASE 2
#define CAPABILITY_BASE 3
#define PACKAGE_PARTS 8
#define CHILD_PACKAGE_PARTS 12

typedef enum { NOT_A_CONTAINER, CHILD_CONTAINER, PARENT_CONTAINER, BAD_CONTAINER } container_kind;

static BOOL app_identifier(PSID sid, DWORD base)
{
	static const SID_IDENTIFIER_AUTHORITY authority = {{0, 0, 0, 0, 0, APP_PACKAGE_AUTHORITY}};
	return !memcmp(GetSidIdentifierAuthority(sid), &authority, sizeof authority) && *GetSidSubAuthorityCount(sid) >= 2 && *GetSidSubAuthority(sid, 0) == base;
}

NATIVE(BOOLEAN) RtlIsCapabilitySid(PSID sid) { return app_identifier(sid, CAPABILITY_BASE); }
NATIVE(BOOLEAN) RtlIsPackageSid(PSID sid) { return app_identifier(sid, PACKAGE_BASE); }

NATIVE(NTSTATUS) RtlGetAppContainerSidType(PSID sid, container_kind *kind)
{
	*kind = NOT_A_CONTAINER;
	if (!RtlIsPackageSid(sid))
		return STATUS_NOT_APPCONTAINER;
	switch (*GetSidSubAuthorityCount(sid)) {
	case PACKAGE_PARTS:
		*kind = PARENT_CONTAINER;
		return STATUS_SUCCESS;
	case CHILD_PACKAGE_PARTS:
		*kind = CHILD_CONTAINER;
		return STATUS_SUCCESS;
	}
	*kind = BAD_CONTAINER;
	return STATUS_NOT_APPCONTAINER;
}

/* The bytes that an identifier may need as text: "S-1-", its authority and each part with the most digits a part can have. */
NATIVE(NTSTATUS) RtlLengthSidAsUnicodeString(PSID sid, ULONG *length)
{
	if (!IsValidSid(sid))
		return STATUS_INVALID_SID;
	const BYTE *const authority = GetSidIdentifierAuthority(sid)->Value;
	*length = (4 + (authority[0] || authority[1] ? 14 : 10) + *GetSidSubAuthorityCount(sid) * 11) * sizeof(WCHAR);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlCheckTokenMembership(HANDLE token, PSID sid, BOOLEAN *member)
{
	BOOL held = FALSE;
	*member = FALSE;
	const NTSTATUS status = done(CheckTokenMembership(token, sid, &held));
	*member = held != FALSE;
	return status;
}

#define MEMBERSHIP_FLAGS 3

NATIVE(NTSTATUS) RtlCheckTokenMembershipEx(HANDLE token, PSID sid, ULONG flags, BOOLEAN *member)
{
	return flags & ~MEMBERSHIP_FLAGS ? STATUS_INVALID_PARAMETER : RtlCheckTokenMembership(token, sid, member);
}

/* A program outside of a container has every capability. */
NATIVE(NTSTATUS) RtlCheckTokenCapability(HANDLE token, PSID sid, BOOLEAN *capable)
{
	*capable = RtlIsCapabilitySid(sid);
	return *capable ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

/* Whether an entry that counts for the object itself speaks of the owner's rights. */
NATIVE(BOOLEAN) RtlOwnerAcesPresent(ACL *acl)
{
	ACE_HEADER *entry;
	for (DWORD index = 0; acl && index < acl->AceCount && GetAce(acl, index, (void **)&entry); ++index)
		if (!(entry->AceFlags & INHERIT_ONLY_ACE) && (entry->AceType == ACCESS_ALLOWED_ACE_TYPE || entry->AceType == ACCESS_DENIED_ACE_TYPE) &&
			IsWellKnownSid(&((ACCESS_ALLOWED_ACE *)entry)->SidStart, WinCreatorOwnerRightsSid))
			return TRUE;
	return FALSE;
}
