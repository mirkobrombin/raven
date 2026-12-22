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
