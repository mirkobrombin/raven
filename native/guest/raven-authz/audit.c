/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The audit side of authz.dll. The runtime keeps no security log: a program can describe the events of its checks, which nothing records, and
 * is refused a source of its own in that log, as every account without the right to write there is. */
#include "authz.h"

static BOOL new_event(PAUTHZ_AUDIT_EVENT_HANDLE out)
{
	if (!out)
		return fail(ERROR_INVALID_PARAMETER);
	*out = allocate(1);
	return *out != NULL;
}

EXPORT BOOL WINAPI AuthzInitializeObjectAccessAuditEvent(DWORD flags, AUTHZ_AUDIT_EVENT_TYPE_HANDLE type, PWSTR operation, PWSTR object_type, PWSTR object,
	PWSTR information, PAUTHZ_AUDIT_EVENT_HANDLE out, DWORD count, ...)
{
	return new_event(out);
}

EXPORT BOOL WINAPI AuthzInitializeObjectAccessAuditEvent2(DWORD flags, AUTHZ_AUDIT_EVENT_TYPE_HANDLE type, PWSTR operation, PWSTR object_type, PWSTR object,
	PWSTR information, PWSTR more_information, PAUTHZ_AUDIT_EVENT_HANDLE out, DWORD count, ...)
{
	return new_event(out);
}

EXPORT BOOL WINAPI AuthzFreeAuditEvent(AUTHZ_AUDIT_EVENT_HANDLE event)
{
	if (!event)
		return fail(ERROR_INVALID_PARAMETER);
	release(event);
	return TRUE;
}

EXPORT BOOL WINAPI AuthzOpenObjectAudit(DWORD flags, AUTHZ_CLIENT_CONTEXT_HANDLE client, PAUTHZ_ACCESS_REQUEST request, AUTHZ_AUDIT_EVENT_HANDLE event,
	PSECURITY_DESCRIPTOR descriptor, PSECURITY_DESCRIPTOR *more, DWORD count, PAUTHZ_ACCESS_REPLY reply)
{
	return client && request && descriptor && reply ? TRUE : fail(ERROR_INVALID_PARAMETER);
}

EXPORT BOOL WINAPI AuthzEvaluateSacl(AUTHZ_CLIENT_CONTEXT_HANDLE client, PAUTHZ_ACCESS_REQUEST request, PACL list, ACCESS_MASK granted, WINBOOL given, PBOOL audit)
{
	if (!client || !request || !audit)
		return fail(ERROR_INVALID_PARAMETER);
	*audit = FALSE;
	return TRUE;
}

EXPORT BOOL WINAPI AuthzInstallSecurityEventSource(DWORD flags, PAUTHZ_SOURCE_SCHEMA_REGISTRATION source) { return fail(ERROR_ACCESS_DENIED); }
EXPORT BOOL WINAPI AuthzUninstallSecurityEventSource(DWORD flags, PCWSTR name) { return fail(ERROR_ACCESS_DENIED); }

EXPORT BOOL WINAPI AuthzEnumerateSecurityEventSources(DWORD flags, PAUTHZ_SOURCE_SCHEMA_REGISTRATION sources, PDWORD count, PDWORD size)
{
	if (!count || !size)
		return fail(ERROR_INVALID_PARAMETER);
	*count = *size = 0;
	return TRUE;
}

EXPORT BOOL WINAPI AuthzRegisterSecurityEventSource(DWORD flags, PCWSTR name, PAUTHZ_SECURITY_EVENT_PROVIDER_HANDLE out)
{
	return fail(name && out ? ERROR_ACCESS_DENIED : ERROR_INVALID_PARAMETER);
}

EXPORT BOOL WINAPI AuthzUnregisterSecurityEventSource(DWORD flags, PAUTHZ_SECURITY_EVENT_PROVIDER_HANDLE provider) { return fail(ERROR_INVALID_PARAMETER); }

EXPORT BOOL WINAPI AuthzReportSecurityEvent(DWORD flags, AUTHZ_SECURITY_EVENT_PROVIDER_HANDLE provider, DWORD number, PSID user, DWORD count, ...)
{
	return fail(ERROR_INVALID_PARAMETER);
}

EXPORT BOOL WINAPI AuthzReportSecurityEventFromParams(DWORD flags, AUTHZ_SECURITY_EVENT_PROVIDER_HANDLE provider, DWORD number, PSID user, PAUDIT_PARAMS parameters)
{
	return fail(ERROR_INVALID_PARAMETER);
}

/* Central access policies come from a domain. There are none, so they never change. */
EXPORT BOOL WINAPI AuthzRegisterCapChangeNotification(PAUTHZ_CAP_CHANGE_SUBSCRIPTION_HANDLE out, LPTHREAD_START_ROUTINE tell, PVOID argument)
{
	if (!out || !tell)
		return fail(ERROR_INVALID_PARAMETER);
	*out = allocate(1);
	return *out != NULL;
}

EXPORT BOOL WINAPI AuthzUnregisterCapChangeNotification(AUTHZ_CAP_CHANGE_SUBSCRIPTION_HANDLE subscription)
{
	if (!subscription)
		return fail(ERROR_INVALID_PARAMETER);
	release(subscription);
	return TRUE;
}

EXPORT BOOL WINAPI AuthzFreeCentralAccessPolicyCache(void) { return TRUE; }
