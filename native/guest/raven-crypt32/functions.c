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
