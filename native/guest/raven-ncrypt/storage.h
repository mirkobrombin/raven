/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of the key storage component share. The keys themselves live in bcrypt.dll; this library names them, says what they may
 * be used for, and keeps the named ones in files. */
#ifndef RAVEN_NCRYPT_STORAGE_H
#define RAVEN_NCRYPT_STORAGE_H

#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000006
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <string.h>

#ifndef NCRYPTBUFFER_ECC_CURVE_NAME
#define NCRYPTBUFFER_ECC_CURVE_NAME 60
#endif

enum { PROVIDER_MAGIC = 0x5652504e, KEY_MAGIC = 0x59454b4e, SECRET_MAGIC = 0x4345534e };
enum { ALGORITHM_LENGTH = 32, PROPERTY_LENGTH = NCRYPT_MAX_PROPERTY_NAME + 1, NAME_LENGTH = NCRYPT_MAX_KEY_NAME_LENGTH + 1 };

struct algorithm {
	const WCHAR *name, *group, *private_blob;
	DWORD interface_id, operations;
	DWORD least, most, step, usual;
};

/* What every handle leads to starts with this. Handles are looked for among those given out, as a program may ask about any number. */
struct object {
	DWORD magic;
	struct object *next;
};

struct provider {
	struct object object;
};

struct property {
	struct property *next;
	DWORD flags, size;
	WCHAR name[PROPERTY_LENGTH];
	BYTE data[1];
};

struct key {
	struct object object;
	NCRYPT_PROV_HANDLE provider;
	const struct algorithm *algorithm;
	BCRYPT_KEY_HANDLE handle;
	/* Whether it is finished, has its private half, and is kept in a file under its name. */
	BOOL ready, secret, saved, machine;
	DWORD bits, policy, usage, spec;
	WCHAR name[NAME_LENGTH], curve[ALGORITHM_LENGTH], mode[ALGORITHM_LENGTH];
	struct property *properties;
};

struct secret {
	struct object object;
	BCRYPT_SECRET_HANDLE handle;
};

__declspec(dllimport) NTSTATUS WINAPI RavenWriteKeyFile(BCRYPT_KEY_HANDLE key, const WCHAR *password, DWORD password_size, DWORD iterations, const BYTE *salt, DWORD salt_size, BYTE *file, DWORD size, DWORD *needed);
__declspec(dllimport) NTSTATUS WINAPI RavenReadKeyFile(const BYTE *file, DWORD size, const WCHAR *password, DWORD password_size, BCRYPT_KEY_HANDLE *key);

void *take(SIZE_T size);
void give_back(void *block);
SECURITY_STATUS security_status(NTSTATUS status);
/* Gives a value of a known size, or the size alone when there is no buffer. */
SECURITY_STATUS give(const void *value, DWORD size, void *buffer, DWORD room, DWORD *needed);

const struct algorithm *find_algorithm(const WCHAR *name);
/* Makes an object known by its address, forgets it, and finds the one of a kind that a handle names. */
void give_out(struct object *object, DWORD magic);
void take_in(struct object *object);
void *find_object(ULONG_PTR handle, DWORD magic);
BOOL is_provider(NCRYPT_HANDLE handle);
struct key *key_of(NCRYPT_HANDLE handle);
struct key *new_key(NCRYPT_PROV_HANDLE provider, const struct algorithm *algorithm, const WCHAR *name, DWORD flags);
void free_key(struct key *key);
SECURITY_STATUS set_custom_property(struct key *key, const WCHAR *name, const void *data, DWORD size, DWORD flags);
/* Opens the algorithm of a key, on its curve when it names one. */
SECURITY_STATUS open_algorithm(const struct key *key, BCRYPT_ALG_HANDLE *handle);
SECURITY_STATUS load_blob(struct key *key, const WCHAR *type, BYTE *blob, DWORD size);
SECURITY_STATUS copy_blob(const struct key *key, const WCHAR *type, BYTE **blob, DWORD *size);

/* The files of named keys. */
BOOL key_file(const WCHAR *name, BOOL machine, WCHAR path[MAX_PATH], const WCHAR **leaf);
BOOL key_folder(BOOL machine, WCHAR path[MAX_PATH]);
BOOL key_exists(const WCHAR *name, BOOL machine);
SECURITY_STATUS save_key(struct key *key);
SECURITY_STATUS open_saved_key(NCRYPT_PROV_HANDLE provider, const WCHAR *path, struct key **out);

#endif
