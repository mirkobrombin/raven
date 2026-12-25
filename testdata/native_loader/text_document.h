/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A document that the text services can read and write, for the programs that test them. It writes down what matters of what it is asked; how
 * often its text is read does not. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <objbase.h>
#include <olectl.h>
#include <msctf.h>
#include <textstor.h>

#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)
#define LENGTH(array) ((int)(sizeof (array) / sizeof *(array)))

static char lines[32768], *end = lines;
static BOOL silent;

static void note(const char *format, ...)
{
	va_list values;
	if (silent)
		return;
	va_start(values, format);
	end += wvsprintfA(end, format, values);
	va_end(values);
}

static void say(const char *text, int length)
{
	DWORD done;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, length, &done, NULL);
}

static ULONG WINAPI stay(void *self) { return 2; }

static WCHAR text[256] = L"The first line";
static LONG length = 14, selected_from = 4, selected_to = 9;
static DWORD lock;
static BOOL refuse;
static ITextStoreACPSink *services;
static DWORD services_mask;
static HWND window;

static HRESULT WINAPI store_query(ITextStoreACP *self, REFIID iid, void **out);

static HRESULT WINAPI store_advise(ITextStoreACP *self, REFIID iid, IUnknown *sink, DWORD mask)
{
	HRESULT result = E_NOINTERFACE;
	note(" advise(%x)", mask);
	services_mask = mask;
	if (!services)
		result = CALL(sink, QueryInterface, &IID_ITextStoreACPSink, (void **)&services);
	return result;
}

static HRESULT WINAPI store_unadvise(ITextStoreACP *self, IUnknown *sink)
{
	note(" unadvise");
	if (services)
		CALL(services, Release);
	services = NULL;
	return S_OK;
}

static HRESULT WINAPI store_lock(ITextStoreACP *self, DWORD wanted, HRESULT *session)
{
	note(" lock(%x)", wanted);
	if (refuse) {
		*session = TS_E_SYNCHRONOUS;
		return S_OK;
	}
	if (lock) {
		*session = TS_E_SYNCHRONOUS;
		return S_OK;
	}
	lock = wanted & ~TS_LF_SYNC;
	*session = CALL(services, OnLockGranted, lock);
	lock = 0;
	note(" unlock");
	return S_OK;
}

static HRESULT WINAPI store_status(ITextStoreACP *self, TS_STATUS *status)
{
	*status = (TS_STATUS){0, TS_SS_NOHIDDENTEXT};
	return S_OK;
}

static HRESULT WINAPI store_query_insert(ITextStoreACP *self, LONG from, LONG to, ULONG count, LONG *out_from, LONG *out_to)
{
	note(" may(%d,%d,%d)", from, to, count);
	*out_from = from;
	*out_to = to;
	return S_OK;
}
