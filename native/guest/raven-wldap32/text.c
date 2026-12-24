/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: memory, and texts between a program and a directory. */
#include "directory.h"

void *make_room(SIZE_T size) { return LocalAlloc(LPTR, max(size, 1)); }
void give_back(void *memory) { LocalFree(memory); }

void *copy_bytes(const void *bytes, SIZE_T size)
{
	/* One more, so that bytes read as a text end. */
	BYTE *const made = make_room(size + 1);
	if (made)
		memcpy(made, bytes, size);
	return made;
}

static char *narrowed(const WCHAR *text, int length, UINT page)
{
	const int size = WideCharToMultiByte(page, 0, text, length, NULL, 0, NULL, NULL);
	char *const made = make_room((SIZE_T)size + 1);
	if (made && size)
		WideCharToMultiByte(page, 0, text, length, made, size, NULL, NULL);
	return made;
}

static WCHAR *widened(const char *text, int length, UINT page)
{
	const int size = MultiByteToWideChar(page, 0, text, length, NULL, 0);
	WCHAR *const made = make_room(((SIZE_T)size + 1) * sizeof *made);
	if (made && size)
		MultiByteToWideChar(page, 0, text, length, made, size);
	return made;
}

char *to_utf8(const void *text, BOOL narrow)
{
	WCHAR *wide;
	char *made;
	if (!text)
		return NULL;
	if (!narrow)
		return narrowed(text, -1, CP_UTF8);
	if (!(wide = widened(text, -1, CP_ACP)))
		return NULL;
	made = narrowed(wide, -1, CP_UTF8);
	give_back(wide);
	return made;
}

void *from_utf8(const char *text, int size, BOOL narrow)
{
	WCHAR *wide;
	char *made;
	if (!text)
		return NULL;
	wide = widened(text, size, CP_UTF8);
	if (!narrow || !wide)
		return wide;
	made = narrowed(wide, -1, CP_ACP);
	give_back(wide);
	return made;
}

DWORD list_length(void *const *list)
{
	DWORD count = 0;
	while (list && list[count])
		++count;
	return count;
}

void free_list(void **list)
{
	void **one;
	for (one = list; one && *one; ++one)
		give_back(*one);
	give_back(list);
}

/* ---- what programs call ---- */

void __cdecl ldap_memfreeW(PWCHAR text) { give_back(text); }
void __cdecl ldap_memfreeA(PCHAR text) { give_back(text); }

int __cdecl LdapUTF8ToUnicode(LPCSTR from, int size, LPWSTR to, int room) { return MultiByteToWideChar(CP_UTF8, 0, from, size, to, room); }

int __cdecl LdapUnicodeToUTF8(LPCWSTR from, int size, LPSTR to, int room)
{
	return WideCharToMultiByte(CP_UTF8, 0, from, size, to, room, NULL, NULL);
}

ULONG __cdecl ldap_count_valuesW(PWCHAR *values) { return list_length((void **)values); }
ULONG __cdecl ldap_count_valuesA(PCHAR *values) { return list_length((void **)values); }
ULONG __cdecl ldap_count_values_len(struct berval **values) { return list_length((void **)values); }

ULONG __cdecl ldap_value_freeW(PWCHAR *values)
{
	free_list((void **)values);
	return LDAP_SUCCESS;
}

ULONG __cdecl ldap_value_freeA(PCHAR *values)
{
	free_list((void **)values);
	return LDAP_SUCCESS;
}

ULONG __cdecl ldap_value_free_len(struct berval **values)
{
	ber_bvecfree(values);
	return LDAP_SUCCESS;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	WSADATA data;
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(instance);
		return !WSAStartup(MAKEWORD(2, 2), &data);
	}
	if (reason == DLL_PROCESS_DETACH && !reserved)
		WSACleanup();
	return TRUE;
}
