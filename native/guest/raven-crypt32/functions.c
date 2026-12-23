/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "crypt_private.h"

/* The functions that programs give for object identifiers: some are handed over while the program runs, others are named in the registry,
 * under the encoding, the function and the identifier, with the library that holds them. */

#define OID_KEY "Software\\Microsoft\\Cryptography\\OID"
#define ENCODING_KEY "EncodingType "
#define PATH_ROOM 1024
/* The value CryptFlags of a function in the registry that goes before those handed over. */
#define BEFORE_INSTALLED 1

/* A function handed over. The one of a whole kind has no identifier. */
struct installed {
	struct installed *next;
	DWORD encoding;
	char *oid;
	void *address;
};

struct function_set {
	struct function_set *next;
	char *name;
	struct installed *first;
};

/* What a program holds while it uses a function: the library to let go, and where a walk through the defaults has got to. */
struct held_function {
	HMODULE library;
	const struct installed *entry;
};

static SRWLOCK sets_lock = SRWLOCK_INIT;
static struct function_set *sets;

static BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* The certificate encoding counts when there is one, the message encoding otherwise. */
static DWORD one_encoding(DWORD encoding)
{
	return encoding & CERT_ENCODING_TYPE_MASK ? encoding & CERT_ENCODING_TYPE_MASK : encoding & CMSG_ENCODING_TYPE_MASK;
}

/* Identifiers up to 65535 are numbers and not text. They are written as #number. */
static const char *oid_text(const char *oid, char *room)
{
	if (!IS_INTRESOURCE(oid))
		return oid;
	*room = '#';
	put_decimal(room + 1, (DWORD)(ULONG_PTR)oid, 1);
	return room;
}

static char *copy_text(const char *text)
{
	char *copy = crypt_allocate(lstrlenA(text) + 1);

	return copy ? lstrcpyA(copy, text) : NULL;
}

static struct function_set *find_set(const char *name)
{
	struct function_set *set;

	for (set = sets; set && lstrcmpiA(set->name, name); set = set->next)
		;
	return set;
}

HCRYPTOIDFUNCSET WINAPI CryptInitOIDFunctionSet(LPCSTR name, DWORD flags)
{
	struct function_set *set;

	if (!name) {
		SetLastError((DWORD)E_INVALIDARG);
		return NULL;
	}
	AcquireSRWLockExclusive(&sets_lock);
	set = find_set(name);
	if (!set && (set = crypt_allocate(sizeof *set))) {
		if ((set->name = copy_text(name))) {
			set->next = sets;
			sets = set;
		} else {
			crypt_free(set);
			set = NULL;
		}
	}
	ReleaseSRWLockExclusive(&sets_lock);
	if (!set)
		SetLastError(ERROR_OUTOFMEMORY);
	return set;
}

static void free_entries(struct installed *entry)
{
	while (entry) {
		struct installed *next = entry->next;

		crypt_free(entry->oid);
		crypt_free(entry);
		entry = next;
	}
}

BOOL WINAPI CryptInstallOIDFunctionAddress(HMODULE module, DWORD encoding, LPCSTR name, DWORD count, const CRYPT_OID_FUNC_ENTRY *entries, DWORD flags)
{
	struct function_set *set;
	struct installed *first = NULL, **end = &first, **at;
	char number[16];
	DWORD index;

	if (count && !entries)
		return fail((DWORD)E_INVALIDARG);
	if (!(set = CryptInitOIDFunctionSet(name, 0)))
		return FALSE;
	for (index = 0; index < count; ++index) {
		const char *oid = oid_text(entries[index].pszOID, number);
		struct installed *entry = crypt_allocate(sizeof *entry);

		if (!entry || (lstrcmpiA(oid, CRYPT_DEFAULT_OID) && !(entry->oid = copy_text(oid)))) {
			crypt_free(entry);
			free_entries(first);
			return fail(ERROR_OUTOFMEMORY);
		}
		entry->encoding = one_encoding(encoding);
		entry->address = entries[index].pvFuncAddr;
		*end = entry;
		end = &entry->next;
	}
	AcquireSRWLockExclusive(&sets_lock);
	at = &set->first;
	while (!(flags & CRYPT_INSTALL_OID_FUNC_BEFORE_FLAG) && *at)
		at = &(*at)->next;
	*end = *at;
	*at = first;
	ReleaseSRWLockExclusive(&sets_lock);
	return TRUE;
}

/* The key of a function: nothing after the encoding when there is no name, nothing after the name when there is no identifier. */
static BOOL key_path(char *path, DWORD encoding, const char *name, const char *oid)
{
	char number[16];
	const char *const parts[] = {OID_KEY "\\" ENCODING_KEY, number, name ? "\\" : "", name ? name : "", oid ? "\\" : "", oid ? oid : ""};
	DWORD size = 0, index;

	put_decimal(number, encoding, 1);
	for (index = 0; index < ARRAYSIZE(parts); ++index) {
		const DWORD length = lstrlenA(parts[index]);

		if (length >= PATH_ROOM - size)
			return fail((DWORD)E_INVALIDARG);
		lstrcpyA(path + size, parts[index]);
		size += length;
	}
	return TRUE;
}
