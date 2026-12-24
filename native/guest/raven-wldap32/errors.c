/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the codes that directories and this client answer with. */
#include "directory.h"

typedef struct {
	ULONG code, windows;
	const char *narrow;
	const WCHAR *wide;
} meaning;

#define MEANING(code, windows, text) {code, windows, text, L##text}

static const meaning meanings[] = {
	MEANING(LDAP_SUCCESS, ERROR_SUCCESS, "Success"),
	MEANING(LDAP_OPERATIONS_ERROR, ERROR_DS_OPERATIONS_ERROR, "Operations Error"),
	MEANING(LDAP_PROTOCOL_ERROR, ERROR_DS_PROTOCOL_ERROR, "Protocol Error"),
	MEANING(LDAP_TIMELIMIT_EXCEEDED, ERROR_DS_TIMELIMIT_EXCEEDED, "Timelimit Exceeded"),
	MEANING(LDAP_SIZELIMIT_EXCEEDED, ERROR_DS_SIZELIMIT_EXCEEDED, "Sizelimit Exceeded"),
	MEANING(LDAP_COMPARE_FALSE, ERROR_DS_COMPARE_FALSE, "Compare False"),
	MEANING(LDAP_COMPARE_TRUE, ERROR_DS_COMPARE_TRUE, "Compare True"),
	MEANING(LDAP_AUTH_METHOD_NOT_SUPPORTED, ERROR_DS_AUTH_METHOD_NOT_SUPPORTED, "Authentication Method Not Supported"),
	MEANING(LDAP_STRONG_AUTH_REQUIRED, ERROR_DS_STRONG_AUTH_REQUIRED, "Strong Authentication Required"),
	MEANING(LDAP_PARTIAL_RESULTS, ERROR_MORE_DATA, "Partial Results And Referral Received"),
	MEANING(LDAP_REFERRAL, ERROR_DS_REFERRAL, "Referral"),
	MEANING(LDAP_ADMIN_LIMIT_EXCEEDED, ERROR_DS_ADMIN_LIMIT_EXCEEDED, "Administration Limit Exceeded"),
	MEANING(LDAP_UNAVAILABLE_CRIT_EXTENSION, ERROR_DS_UNAVAILABLE_CRIT_EXTENSION, "Unavailable Critical Extension"),
	MEANING(LDAP_CONFIDENTIALITY_REQUIRED, ERROR_DS_CONFIDENTIALITY_REQUIRED, "Confidentiality Required"),
	MEANING(LDAP_SASL_BIND_IN_PROGRESS, ERROR_MORE_DATA, "Sasl Bind In Progress"),
	MEANING(LDAP_NO_SUCH_ATTRIBUTE, ERROR_DS_NO_ATTRIBUTE_OR_VALUE, "No Such Attribute"),
	MEANING(LDAP_UNDEFINED_TYPE, ERROR_DS_ATTRIBUTE_TYPE_UNDEFINED, "Undefined Type"),
	MEANING(LDAP_INAPPROPRIATE_MATCHING, ERROR_DS_INAPPROPRIATE_MATCHING, "Inappropriate Matching"),
	MEANING(LDAP_CONSTRAINT_VIOLATION, ERROR_DS_CONSTRAINT_VIOLATION, "Constraint Violation"),
	MEANING(LDAP_ATTRIBUTE_OR_VALUE_EXISTS, ERROR_DS_ATTRIBUTE_OR_VALUE_EXISTS, "Attribute Or Value Exists"),
	MEANING(LDAP_INVALID_SYNTAX, ERROR_DS_INVALID_ATTRIBUTE_SYNTAX, "Invalid Syntax"),
	MEANING(LDAP_NO_SUCH_OBJECT, ERROR_DS_NO_SUCH_OBJECT, "No Such Object"),
	MEANING(LDAP_ALIAS_PROBLEM, ERROR_DS_ALIAS_PROBLEM, "Alias Problem"),
	MEANING(LDAP_INVALID_DN_SYNTAX, ERROR_DS_INVALID_DN_SYNTAX, "Invalid DN Syntax"),
	MEANING(LDAP_IS_LEAF, ERROR_DS_IS_LEAF, "Is Leaf"),
	MEANING(LDAP_ALIAS_DEREF_PROBLEM, ERROR_DS_ALIAS_DEREF_PROBLEM, "Alias Dereference Problem"),
	MEANING(LDAP_INAPPROPRIATE_AUTH, ERROR_DS_INAPPROPRIATE_AUTH, "Inappropriate Authentication"),
	MEANING(LDAP_INVALID_CREDENTIALS, ERROR_LOGON_FAILURE, "Invalid Credentials"),
	MEANING(LDAP_INSUFFICIENT_RIGHTS, ERROR_ACCESS_DENIED, "Insufficient Rights"),
	MEANING(LDAP_BUSY, ERROR_DS_BUSY, "Busy"),
	MEANING(LDAP_UNAVAILABLE, ERROR_DS_UNAVAILABLE, "Unavailable"),
	MEANING(LDAP_UNWILLING_TO_PERFORM, ERROR_DS_UNWILLING_TO_PERFORM, "Unwilling To Perform"),
	MEANING(LDAP_LOOP_DETECT, ERROR_DS_LOOP_DETECT, "Loop Detected"),
	MEANING(LDAP_SORT_CONTROL_MISSING, ERROR_DS_SORT_CONTROL_MISSING, "Sort Control Missing"),
	MEANING(LDAP_OFFSET_RANGE_ERROR, ERROR_DS_OFFSET_RANGE_ERROR, "Index Range Error"),
	MEANING(LDAP_NAMING_VIOLATION, ERROR_DS_NAMING_VIOLATION, "Naming Violation"),
	MEANING(LDAP_OBJECT_CLASS_VIOLATION, ERROR_DS_OBJ_CLASS_VIOLATION, "Object Class Violation"),
	MEANING(LDAP_NOT_ALLOWED_ON_NONLEAF, ERROR_DS_CANT_ON_NON_LEAF, "Not Allowed On Non-leaf"),
	MEANING(LDAP_NOT_ALLOWED_ON_RDN, ERROR_DS_CANT_ON_RDN, "Not Allowed On RDN"),
	MEANING(LDAP_ALREADY_EXISTS, ERROR_OBJECT_ALREADY_EXISTS, "Already Exists"),
	MEANING(LDAP_NO_OBJECT_CLASS_MODS, ERROR_DS_CANT_MOD_OBJ_CLASS, "No Object Class Modifications"),
	MEANING(LDAP_RESULTS_TOO_LARGE, ERROR_DS_OBJECT_RESULTS_TOO_LARGE, "Results Too Large"),
	MEANING(LDAP_AFFECTS_MULTIPLE_DSAS, ERROR_DS_AFFECTS_MULTIPLE_DSAS, "Affects Multiple Directory Service Agents"),
	MEANING(LDAP_VIRTUAL_LIST_VIEW_ERROR, ERROR_DS_GENERIC_ERROR, "Virtual List View Error"),
	MEANING(LDAP_OTHER, ERROR_DS_GENERIC_ERROR, "Other"),
	MEANING(LDAP_SERVER_DOWN, ERROR_DS_SERVER_DOWN, "Server Down"),
	MEANING(LDAP_LOCAL_ERROR, ERROR_DS_LOCAL_ERROR, "Local Error"),
	MEANING(LDAP_ENCODING_ERROR, ERROR_DS_ENCODING_ERROR, "Encoding Error"),
	MEANING(LDAP_DECODING_ERROR, ERROR_DS_DECODING_ERROR, "Decoding Error"),
	MEANING(LDAP_TIMEOUT, ERROR_TIMEOUT, "Timeout"),
	MEANING(LDAP_AUTH_UNKNOWN, ERROR_DS_AUTH_UNKNOWN, "Unknown Authentication Error"),
	MEANING(LDAP_FILTER_ERROR, ERROR_DS_FILTER_UNKNOWN, "Filter Error"),
	MEANING(LDAP_USER_CANCELLED, ERROR_CANCELLED, "User Cancelled"),
	MEANING(LDAP_PARAM_ERROR, ERROR_INVALID_PARAMETER, "Parameter Error"),
	MEANING(LDAP_NO_MEMORY, ERROR_NOT_ENOUGH_MEMORY, "No Memory"),
	MEANING(LDAP_CONNECT_ERROR, ERROR_CONNECTION_REFUSED, "Connect Error"),
	MEANING(LDAP_NOT_SUPPORTED, ERROR_DS_NOT_SUPPORTED, "Not Supported"),
	MEANING(LDAP_CONTROL_NOT_FOUND, ERROR_DS_CONTROL_NOT_FOUND, "Control Not Found"),
	MEANING(LDAP_NO_RESULTS_RETURNED, ERROR_DS_NO_RESULTS_RETURNED, "No Results Returned"),
	MEANING(LDAP_MORE_RESULTS_TO_RETURN, ERROR_MORE_DATA, "More Results To Return"),
	MEANING(LDAP_CLIENT_LOOP, ERROR_DS_CLIENT_LOOP, "Client Loop"),
	MEANING(LDAP_REFERRAL_LIMIT_EXCEEDED, ERROR_DS_REFERRAL_LIMIT_EXCEEDED, "Referral Limit Exceeded"),
};

static const meaning *meaning_of(ULONG code)
{
	static const meaning unknown = MEANING(0, ERROR_DS_GENERIC_ERROR, "Unknown Error");
	DWORD index;
	for (index = 0; index < ARRAYSIZE(meanings); ++index)
		if (meanings[index].code == code)
			return &meanings[index];
	return &unknown;
}

ULONG __cdecl LdapMapErrorToWin32(ULONG code) { return meaning_of(code)->windows; }
PWCHAR __cdecl ldap_err2stringW(ULONG code) { return (WCHAR *)meaning_of(code)->wide; }
PCHAR __cdecl ldap_err2stringA(ULONG code) { return (char *)meaning_of(code)->narrow; }

void __cdecl ldap_perror(LDAP *ld, const PCHAR text)
{
	OutputDebugStringA(text ? text : "");
	OutputDebugStringA(": ");
	OutputDebugStringA(meaning_of(ld ? ld->ld_errno : LDAP_PARAM_ERROR)->narrow);
	OutputDebugStringA("\n");
}

/* ---- the last error of a thread ---- */

static volatile LONG own_slot = -1;

static DWORD error_slot(void)
{
	if (own_slot == -1) {
		const DWORD made = TlsAlloc();
		if (made != TLS_OUT_OF_INDEXES && InterlockedCompareExchange(&own_slot, (LONG)made, -1) != -1)
			TlsFree(made);
	}
	return (DWORD)own_slot;
}

void set_last_error(ULONG status)
{
	const DWORD slot = error_slot();
	const DWORD last = GetLastError();
	if (slot != TLS_OUT_OF_INDEXES)
		TlsSetValue(slot, (void *)(ULONG_PTR)status);
	SetLastError(last);
}

ULONG __cdecl LdapGetLastError(void)
{
	const DWORD last = GetLastError();
	const DWORD slot = error_slot();
	const ULONG status = slot != TLS_OUT_OF_INDEXES ? (ULONG)(ULONG_PTR)TlsGetValue(slot) : LDAP_SUCCESS;
	SetLastError(last);
	return status;
}

ULONG report(connection *self, ULONG status)
{
	if (self)
		self->public.ld_errno = status;
	set_last_error(status);
	return status;
}
