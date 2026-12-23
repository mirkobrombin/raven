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

static BOOL open_function(DWORD encoding, const char *name, const char *oid, HKEY *key)
{
	char path[PATH_ROOM], number[16];
	LSTATUS status;

	if (!key_path(path, one_encoding(encoding), name, oid_text(oid, number)))
		return FALSE;
	status = RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, key);
	return !status || fail(status);
}

static BOOL create_function(DWORD encoding, const char *name, const char *oid, HKEY *key)
{
	char path[PATH_ROOM], number[16];
	LSTATUS status;

	if (!name || !oid)
		return fail((DWORD)E_INVALIDARG);
	if (!key_path(path, one_encoding(encoding), name, oid_text(oid, number)))
		return FALSE;
	status = RegCreateKeyExA(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, key, NULL);
	return !status || fail(status);
}

/* A value and its size, with zeros after it. */
static void *read_value(HKEY key, LPCWSTR name, DWORD *kind, DWORD *size)
{
	void *data;

	*size = 0;
	if (RegQueryValueExW(key, name, NULL, kind, NULL, size) || !(data = crypt_allocate(*size + 2 * sizeof(WCHAR))))
		return NULL;
	if (!RegQueryValueExW(key, name, NULL, kind, data, size))
		return data;
	crypt_free(data);
	return NULL;
}

static HMODULE load_library(LPCWSTR name)
{
	WCHAR path[MAX_PATH];
	const DWORD size = ExpandEnvironmentStringsW(name, path, MAX_PATH);

	return size && size <= MAX_PATH ? LoadLibraryW(path) : NULL;
}

static BOOL hold(HMODULE library, const struct installed *entry, void *function, void **address, HCRYPTOIDFUNCADDR *out)
{
	struct held_function *held = crypt_allocate(sizeof *held);

	if (!held) {
		if (library)
			FreeLibrary(library);
		return fail(ERROR_OUTOFMEMORY);
	}
	held->library = library;
	held->entry = entry;
	*address = function;
	*out = held;
	return TRUE;
}

/* A function from a library, which the program holds as long as it uses the function. */
static BOOL hold_from(LPCWSTR path, const char *name, void **address, HCRYPTOIDFUNCADDR *out)
{
	const HMODULE library = load_library(path);
	const FARPROC function = library ? GetProcAddress(library, name) : NULL;

	if (function)
		return hold(library, NULL, (void *)function, address, out);
	if (library)
		FreeLibrary(library);
	return fail(library ? ERROR_PROC_NOT_FOUND : ERROR_MOD_NOT_FOUND);
}

/* The next function handed over for an identifier, or for the whole kind, after another one. */
static const struct installed *next_installed(const struct function_set *set, const struct installed *after, DWORD encoding, const char *oid)
{
	const struct installed *at;

	AcquireSRWLockShared(&sets_lock);
	for (at = after ? after->next : set->first; at; at = at->next)
		if (at->encoding == one_encoding(encoding) && (oid ? at->oid && !lstrcmpiA(at->oid, oid) : !at->oid))
			break;
	ReleaseSRWLockShared(&sets_lock);
	return at;
}

BOOL WINAPI CryptGetOIDFunctionAddress(HCRYPTOIDFUNCSET functions, DWORD encoding, LPCSTR oid, DWORD flags, void **address, HCRYPTOIDFUNCADDR *out)
{
	const struct function_set *set = functions;
	const struct installed *entry;
	DWORD kind, size, before = 0;
	char number[16];
	WCHAR *library = NULL;
	char *name = NULL;
	BOOL found;
	HKEY key;

	if (!set || !oid || !address || !out)
		return fail((DWORD)E_INVALIDARG);
	*address = NULL;
	*out = NULL;
	entry = next_installed(set, NULL, encoding, oid_text(oid, number));
	if (!(flags & CRYPT_GET_INSTALLED_OID_FUNC_FLAG) && open_function(encoding, set->name, oid, &key)) {
		size = sizeof before;
		if (RegQueryValueExW(key, CRYPT_OID_REG_FLAGS_VALUE_NAME, NULL, &kind, (BYTE *)&before, &size) || kind != REG_DWORD)
			before = 0;
		if (!entry || (before & BEFORE_INSTALLED))
			library = read_value(key, CRYPT_OID_REG_DLL_VALUE_NAME, &kind, &size);
		if (library && !RegQueryValueExA(key, CRYPT_OID_REG_FUNC_NAME_VALUE_NAME_A, NULL, NULL, NULL, &size) && (name = crypt_allocate(size + 1)) &&
			RegQueryValueExA(key, CRYPT_OID_REG_FUNC_NAME_VALUE_NAME_A, NULL, NULL, (BYTE *)name, &size))
			*name = 0;
		RegCloseKey(key);
	}
	if (library)
		found = hold_from(library, name && *name ? name : set->name, address, out);
	else
		found = entry ? hold(NULL, entry, entry->address, address, out) : fail(ERROR_FILE_NOT_FOUND);
	crypt_free(library);
	crypt_free(name);
	return found;
}

BOOL WINAPI CryptFreeOIDFunctionAddress(HCRYPTOIDFUNCADDR function, DWORD flags)
{
	struct held_function *held = function;
	const DWORD error = GetLastError();

	if (held && held->library)
		FreeLibrary(held->library);
	crypt_free(held);
	SetLastError(error);
	return TRUE;
}

/* The libraries for a whole kind of function: texts one after the other, and an empty one. */
static WCHAR *default_libraries(HKEY key, DWORD *length)
{
	DWORD kind, size;
	WCHAR *list = read_value(key, CRYPT_OID_REG_DLL_VALUE_NAME, &kind, &size), *at;

	if (!list || kind != REG_MULTI_SZ) {
		crypt_free(list);
		list = crypt_allocate(sizeof *list);
	}
	for (at = list; at && *at; at += lstrlenW(at) + 1)
		;
	*length = at ? (DWORD)(at - list) + 1 : 0;
	return list;
}

BOOL WINAPI CryptGetDefaultOIDDllList(HCRYPTOIDFUNCSET functions, DWORD encoding, WCHAR *list, DWORD *room)
{
	const struct function_set *set = functions;
	const WCHAR empty = 0;
	WCHAR *libraries = NULL;
	DWORD length = 1;
	BOOL fits;
	HKEY key;

	if (!set || !room)
		return fail((DWORD)E_INVALIDARG);
	if (open_function(encoding, set->name, CRYPT_DEFAULT_OID, &key)) {
		libraries = default_libraries(key, &length);
		RegCloseKey(key);
		if (!libraries)
			return fail(ERROR_OUTOFMEMORY);
	}
	fits = !list || *room >= length;
	if (list && fits)
		CopyMemory(list, libraries ? libraries : &empty, length * sizeof *list);
	*room = length;
	crypt_free(libraries);
	return fits || fail(ERROR_MORE_DATA);
}

BOOL WINAPI CryptGetDefaultOIDFunctionAddress(HCRYPTOIDFUNCSET functions, DWORD encoding, LPCWSTR library, DWORD flags, void **address, HCRYPTOIDFUNCADDR *out)
{
	const struct function_set *set = functions;
	const struct held_function *last;
	const struct installed *entry;

	if (!set || !address || !out)
		return fail((DWORD)E_INVALIDARG);
	*address = NULL;
	if (library) {
		*out = NULL;
		return hold_from(library, set->name, address, out);
	}
	/* Without a library each call goes on from the function the last one gave, which it lets go. */
	last = *out;
	entry = next_installed(set, last ? last->entry : NULL, encoding, NULL);
	CryptFreeOIDFunctionAddress(*out, 0);
	*out = NULL;
	return entry ? hold(NULL, entry, entry->address, address, out) : fail(ERROR_FILE_NOT_FOUND);
}

BOOL WINAPI CryptRegisterOIDFunction(DWORD encoding, LPCSTR name, LPCSTR oid, LPCWSTR library, LPCSTR other_name)
{
	LSTATUS status;
	HKEY key;

	if (!name || !oid)
		return fail((DWORD)E_INVALIDARG);
	if (!library)
		return TRUE;
	if (!create_function(encoding, name, oid, &key))
		return FALSE;
	status = RegSetValueExW(key, CRYPT_OID_REG_DLL_VALUE_NAME, 0, REG_SZ, (const BYTE *)library, (lstrlenW(library) + 1) * sizeof *library);
	if (!status && other_name)
		status = RegSetValueExA(key, CRYPT_OID_REG_FUNC_NAME_VALUE_NAME_A, 0, REG_SZ, (const BYTE *)other_name, lstrlenA(other_name) + 1);
	RegCloseKey(key);
	return !status || fail(status);
}

BOOL WINAPI CryptUnregisterOIDFunction(DWORD encoding, LPCSTR name, LPCSTR oid)
{
	char path[PATH_ROOM], number[16];
	LSTATUS status;

	if (!name || !oid)
		return fail((DWORD)E_INVALIDARG);
	if (!key_path(path, one_encoding(encoding), name, oid_text(oid, number)))
		return FALSE;
	status = RegDeleteKeyA(HKEY_LOCAL_MACHINE, path);
	return !status || fail(status);
}

/* Where a library stands in the list, counted in characters, or the end of the list. */
static DWORD library_place(const WCHAR *list, LPCWSTR library, BOOL *found)
{
	const WCHAR *at;

	for (at = list; *at && lstrcmpiW(at, library); at += lstrlenW(at) + 1)
		;
	*found = *at != 0;
	return (DWORD)(at - list);
}

BOOL WINAPI CryptRegisterDefaultOIDFunction(DWORD encoding, LPCSTR name, DWORD index, LPCWSTR library)
{
	WCHAR *list, *larger = NULL;
	DWORD length, size, place = 0;
	LSTATUS status = ERROR_OUTOFMEMORY;
	BOOL found;
	HKEY key;

	if (!library || !*library)
		return fail((DWORD)E_INVALIDARG);
	if (!create_function(encoding, name, CRYPT_DEFAULT_OID, &key))
		return FALSE;
	size = lstrlenW(library) + 1;
	list = default_libraries(key, &length);
	if (list) {
		library_place(list, library, &found);
		if (found)
			status = ERROR_FILE_EXISTS;
		else if ((larger = crypt_allocate((length + size) * sizeof *larger))) {
			for (; index && list[place]; --index)
				place += lstrlenW(list + place) + 1;
			CopyMemory(larger, list, place * sizeof *list);
			CopyMemory(larger + place, library, size * sizeof *list);
			CopyMemory(larger + place + size, list + place, (length - place) * sizeof *list);
			status = RegSetValueExW(key, CRYPT_OID_REG_DLL_VALUE_NAME, 0, REG_MULTI_SZ, (const BYTE *)larger, (length + size) * sizeof *larger);
		}
	}
	RegCloseKey(key);
	crypt_free(larger);
	crypt_free(list);
	return !status || fail(status);
}

BOOL WINAPI CryptUnregisterDefaultOIDFunction(DWORD encoding, LPCSTR name, LPCWSTR library)
{
	LSTATUS status = ERROR_OUTOFMEMORY;
	DWORD length, place, size, index;
	WCHAR *list;
	BOOL found;
	HKEY key;

	if (!name || !library)
		return fail((DWORD)E_INVALIDARG);
	if (!open_function(encoding, name, CRYPT_DEFAULT_OID, &key))
		return FALSE;
	RegCloseKey(key);
	if (!create_function(encoding, name, CRYPT_DEFAULT_OID, &key))
		return FALSE;
	list = default_libraries(key, &length);
	if (list) {
		place = library_place(list, library, &found);
		status = ERROR_FILE_NOT_FOUND;
		if (found) {
			size = lstrlenW(list + place) + 1;
			for (index = place; index + size < length; ++index)
				list[index] = list[index + size];
			status = RegSetValueExW(key, CRYPT_OID_REG_DLL_VALUE_NAME, 0, REG_MULTI_SZ, (const BYTE *)list, (length - size) * sizeof *list);
		}
	}
	RegCloseKey(key);
	crypt_free(list);
	return !status || fail(status);
}

BOOL WINAPI CryptSetOIDFunctionValue(DWORD encoding, LPCSTR name, LPCSTR oid, LPCWSTR value, DWORD kind, const BYTE *data, DWORD size)
{
	LSTATUS status;
	HKEY key;

	if (!create_function(encoding, name, oid, &key))
		return FALSE;
	status = data ? RegSetValueExW(key, value, 0, kind, data, size) : RegDeleteValueW(key, value);
	RegCloseKey(key);
	return !status || fail(status);
}

BOOL WINAPI CryptGetOIDFunctionValue(DWORD encoding, LPCSTR name, LPCSTR oid, LPCWSTR value, DWORD *kind, BYTE *data, DWORD *size)
{
	LSTATUS status;
	HKEY key;

	if (!name || !oid)
		return fail((DWORD)E_INVALIDARG);
	if (!open_function(encoding, name, oid, &key))
		return FALSE;
	status = RegQueryValueExW(key, value, NULL, kind, data, size);
	RegCloseKey(key);
	return !status || fail(status);
}

/* The values of one function. */
struct values {
	DWORD count;
	DWORD *kinds, *sizes;
	WCHAR **names;
	BYTE **data;
};

static void free_values(struct values *values)
{
	DWORD index;

	for (index = 0; index < values->count; ++index) {
		crypt_free(values->names[index]);
		crypt_free(values->data[index]);
	}
	crypt_free(values->kinds);
	crypt_free(values->sizes);
	crypt_free(values->names);
	crypt_free(values->data);
}

static BOOL read_values(HKEY key, struct values *values)
{
	DWORD count = 0, longest = 0, index;

	RegQueryInfoKeyW(key, NULL, NULL, NULL, NULL, NULL, NULL, &count, &longest, NULL, NULL, NULL);
	values->count = 0;
	values->kinds = crypt_allocate((count + 1) * sizeof *values->kinds);
	values->sizes = crypt_allocate((count + 1) * sizeof *values->sizes);
	values->names = crypt_allocate((count + 1) * sizeof *values->names);
	values->data = crypt_allocate((count + 1) * sizeof *values->data);
	if (!values->kinds || !values->sizes || !values->names || !values->data)
		return FALSE;
	for (index = 0; index < count; ++index) {
		DWORD length = longest + 1;
		WCHAR *name = crypt_allocate(length * sizeof *name);

		if (!name)
			return FALSE;
		values->names[index] = name;
		values->count = index + 1;
		if (RegEnumValueW(key, index, name, &length, NULL, NULL, NULL, NULL) ||
			!(values->data[index] = read_value(key, name, &values->kinds[index], &values->sizes[index])))
			return FALSE;
	}
	return TRUE;
}

/* What an enumeration looks for and whom it tells. */
struct enumeration {
	const char *name, *oid;
	DWORD encoding;
	void *argument;
	PFN_CRYPT_ENUM_OID_FUNC tell;
};

/* Goes on until the program has seen enough. */
static BOOL tell_function(const struct enumeration *how, HKEY parent, DWORD encoding, const char *name, const char *oid)
{
	struct values values;
	BOOL more = TRUE;
	HKEY key;

	if (RegOpenKeyExA(parent, oid, 0, KEY_READ, &key))
		return TRUE;
	if (read_values(key, &values))
		more = how->tell(encoding, name, oid, values.count, values.kinds, (LPCWSTR const *)values.names, (const BYTE *const *)values.data, values.sizes,
			how->argument);
	free_values(&values);
	RegCloseKey(key);
	return more;
}

static BOOL tell_functions(const struct enumeration *how, HKEY parent, DWORD encoding, const char *name)
{
	char oid[256], number[16];
	BOOL more = TRUE;
	DWORD index;
	HKEY key;

	if (RegOpenKeyExA(parent, name, 0, KEY_READ, &key))
		return TRUE;
	if (how->oid)
		more = tell_function(how, key, encoding, name, oid_text(how->oid, number));
	else
		for (index = 0; more; ++index) {
			DWORD length = sizeof oid;

			if (RegEnumKeyExA(key, index, oid, &length, NULL, NULL, NULL, NULL))
				break;
			more = tell_function(how, key, encoding, name, oid);
		}
	RegCloseKey(key);
	return more;
}

static BOOL tell_encoding(const struct enumeration *how, DWORD encoding)
{
	char path[PATH_ROOM], name[256];
	BOOL more = TRUE;
	DWORD index;
	HKEY key;

	if (!key_path(path, encoding, NULL, NULL) || RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key))
		return TRUE;
	if (how->name && *how->name)
		more = tell_functions(how, key, encoding, how->name);
	else
		for (index = 0; more; ++index) {
			DWORD length = sizeof name;

			if (RegEnumKeyExA(key, index, name, &length, NULL, NULL, NULL, NULL))
				break;
			more = tell_functions(how, key, encoding, name);
		}
	RegCloseKey(key);
	return more;
}

BOOL WINAPI CryptEnumOIDFunction(DWORD encoding, LPCSTR name, LPCSTR oid, DWORD flags, void *argument, PFN_CRYPT_ENUM_OID_FUNC tell)
{
	const struct enumeration how = {name, oid, encoding, argument, tell};
	const DWORD prefix = sizeof ENCODING_KEY - 1;
	BOOL more = TRUE;
	char kind[64];
	DWORD index;
	HKEY key;

	if (!tell)
		return fail((DWORD)E_INVALIDARG);
	if (encoding != CRYPT_MATCH_ANY_ENCODING_TYPE)
		return tell_encoding(&how, one_encoding(encoding));
	if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, OID_KEY, 0, KEY_READ, &key))
		return TRUE;
	for (index = 0; more; ++index) {
		DWORD length = sizeof kind, number = 0, at;

		if (RegEnumKeyExA(key, index, kind, &length, NULL, NULL, NULL, NULL))
			break;
		for (at = prefix; at < length && kind[at] >= '0' && kind[at] <= '9'; ++at)
			number = number * 10 + (DWORD)(kind[at] - '0');
		if (length > prefix && at == length)
			more = tell_encoding(&how, number);
	}
	RegCloseKey(key);
	return more;
}
