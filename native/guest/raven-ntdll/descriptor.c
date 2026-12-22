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
