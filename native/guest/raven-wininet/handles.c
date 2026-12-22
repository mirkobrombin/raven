/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

HINSTANCE this_module;

/* Handles are numbers, as programs keep them in places too small for a pointer. */
#define FIRST_NAME 0xcc0004u

static CRITICAL_SECTION table_lock;
static struct handle **table;
static DWORD table_room;
static DWORD response_slot = TLS_OUT_OF_INDEXES;

/* What a server last answered to this thread, for InternetGetLastResponseInfo. */
struct response {
	DWORD error;
	SIZE_T length;
	char text[1];
};

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		WSADATA data;
		this_module = instance;
		InitializeCriticalSection(&table_lock);
		response_slot = TlsAlloc();
		WSAStartup(MAKEWORD(2, 2), &data);
	} else if (reason == DLL_THREAD_DETACH || (reason == DLL_PROCESS_DETACH && !reserved)) {
		give_back(TlsGetValue(response_slot));
		TlsSetValue(response_slot, NULL);
	}
	return TRUE;
}

void remember_response(DWORD error, const char *text, SIZE_T length)
{
	struct response *response = take(sizeof *response + length);
	if (!response)
		return;
	response->error = error;
	response->length = length;
	memcpy(response->text, text, length);
	give_back(TlsGetValue(response_slot));
	TlsSetValue(response_slot, response);
}

static BOOL last_response(DWORD *error, void *buffer, DWORD *size, BOOL wide)
{
	const struct response *response = TlsGetValue(response_slot);
	WCHAR *text;
	BOOL given;
	if (!error || !size)
		return fail(ERROR_INVALID_PARAMETER);
	*error = response ? response->error : 0;
	text = widen(response ? response->text : "");
	if (!text)
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	given = give_text(text, buffer, size, wide, TRUE);
	give_back(text);
	return given;
}

BOOL WINAPI InternetGetLastResponseInfoA(DWORD *error, LPSTR buffer, DWORD *size) { return last_response(error, buffer, size, FALSE); }
BOOL WINAPI InternetGetLastResponseInfoW(DWORD *error, LPWSTR buffer, DWORD *size) { return last_response(error, buffer, size, TRUE); }
