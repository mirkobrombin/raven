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
