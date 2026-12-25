/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven oledb32 component: data sources from connection strings (IDataInitialize), "Provider=MSDASQL;Data Source=stock;User ID=me", from files
 * that hold one, and from what the user picks (IDBPromptInitialize). The names in a string are those the provider gives its properties. */
#include "data.h"
#include <commdlg.h>

typedef struct {
	IDataInitialize face;
	IDBPromptInitialize prompt;
	LONG references;
} initializer;

typedef struct {
	WCHAR *name, *value;
} pair;

typedef struct {
	pair *pairs;
	int count;
} assignments;

/* Names in connection strings that differ from the description of the property, or that a provider without descriptions has, too. */
static const struct {
	const WCHAR *name;
	DBPROPID id;
} known_names[] = {
	{L"Data Source", DBPROP_INIT_DATASOURCE}, {L"Location", DBPROP_INIT_LOCATION}, {L"User ID", DBPROP_AUTH_USERID}, {L"UID", DBPROP_AUTH_USERID},
	{L"Password", DBPROP_AUTH_PASSWORD}, {L"PWD", DBPROP_AUTH_PASSWORD}, {L"Initial Catalog", DBPROP_INIT_CATALOG},
	{L"Extended Properties", DBPROP_INIT_PROVIDERSTRING}, {L"Mode", DBPROP_INIT_MODE}, {L"Prompt", DBPROP_INIT_PROMPT},
	{L"Connect Timeout", DBPROP_INIT_TIMEOUT}, {L"Locale Identifier", DBPROP_INIT_LCID}, {L"Integrated Security", DBPROP_AUTH_INTEGRATED},
	{L"Persist Security Info", DBPROP_AUTH_PERSIST_SENSITIVE_AUTHINFO}, {L"General Timeout", DBPROP_INIT_GENERALTIMEOUT},
	{L"Asynchronous Processing", DBPROP_INIT_ASYNCH}, {L"Window Handle", DBPROP_INIT_HWND}, {L"Protection Level", DBPROP_INIT_PROTECTION_LEVEL},
	{L"Impersonation Level", DBPROP_INIT_IMPERSONATION_LEVEL}, {L"Mask Password", DBPROP_AUTH_MASK_PASSWORD},
	{L"Encrypt Password", DBPROP_AUTH_ENCRYPT_PASSWORD}, {L"Cache Authentication", DBPROP_AUTH_CACHE_AUTHINFO},
	{L"Persist Encrypted", DBPROP_AUTH_PERSIST_ENCRYPTED}, {L"OLE DB Services", DBPROP_INIT_OLEDBSERVICES},
};

/* What Mode may be, besides a number. */
static const struct {
	const WCHAR *name;
	LONG value;
} modes[] = {
	{L"Read", DB_MODE_READ}, {L"Write", DB_MODE_WRITE}, {L"ReadWrite", DB_MODE_READWRITE}, {L"Share Deny Read", DB_MODE_SHARE_DENY_READ},
	{L"Share Deny Write", DB_MODE_SHARE_DENY_WRITE}, {L"Share Exclusive", DB_MODE_SHARE_EXCLUSIVE}, {L"Share Deny None", DB_MODE_SHARE_DENY_NONE},
};

static void free_assignments(assignments *list)
{
	int index;
	for (index = 0; index < list->count; ++index) {
		release_memory(list->pairs[index].name);
		release_memory(list->pairs[index].value);
	}
	release_memory(list->pairs);
	ZeroMemory(list, sizeof *list);
}

static BOOL blank(WCHAR letter) { return letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n'; }

/* A copy without the blanks around. */
static WCHAR *trimmed(const WCHAR *from, int length)
{
	WCHAR *made;
	while (length && blank(*from))
		++from, --length;
	while (length && blank(from[length - 1]))
		--length;
	if ((made = allocate((length + 1) * sizeof(WCHAR))))
		CopyMemory(made, from, length * sizeof(WCHAR));
	return made;
}

/* A value in quotes of either kind holds anything, the quote itself doubled. */
static WCHAR *quoted(const WCHAR **from)
{
	const WCHAR quote = *(*from)++;
	WCHAR *const made = allocate((lstrlenW(*from) + 1) * sizeof(WCHAR)), *out = made;
	while (made && **from) {
		if (**from == quote && *++*from != quote)
			return made;
		*out++ = *(*from)++;
	}
	release_memory(made);
	return NULL;
}
