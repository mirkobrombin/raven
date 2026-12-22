/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <oleauto.h>
#include <winstring.h>

/* The Windows Runtime's error of a thread: RoOriginateError and its relatives keep an IRestrictedErrorInfo for a failure, with the
 * message the caller gave and the system's own text for the result, and the language's exception when there is one;
 * GetRestrictedErrorInfo hands it out once, SetRestrictedErrorInfo puts one in its place and RoClearError takes it away. Each origin is
 * named in Raven's trace, as the reason a program gives up is often there. */

static const IID iid_unknown = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID iid_restricted = {0x82ba7092, 0x4c88, 0x427d, {0xa7, 0xbc, 0x16, 0xdd, 0x93, 0xfe, 0xb6, 0x7e}};
static const IID iid_language = {0x04a2dbf3, 0xdf83, 0x116c, {0x09, 0x46, 0x08, 0x12, 0xab, 0xf6, 0xe0, 0x7d}};

typedef struct restricted_error restricted_error;
typedef struct {
	const void *const *vtbl;
} face;

struct restricted_error {
	face restricted, language;
	LONG refs;
	HRESULT code;
	BSTR description, message;
	IUnknown *exception;
};

typedef HRESULT (WINAPI *details_method)(face *, BSTR *, HRESULT *, BSTR *, BSTR *);

static restricted_error *from_restricted(face *iface) { return CONTAINING_RECORD(iface, restricted_error, restricted); }
static restricted_error *from_language(face *iface) { return CONTAINING_RECORD(iface, restricted_error, language); }

static HRESULT query(restricted_error *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (!memcmp(iid, &iid_unknown, sizeof *iid) || !memcmp(iid, &iid_restricted, sizeof *iid))
		*out = &self->restricted;
	else if (!memcmp(iid, &iid_language, sizeof *iid))
		*out = &self->language;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG release(restricted_error *self)
{
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		SysFreeString(self->description);
		SysFreeString(self->message);
		if (self->exception)
			IUnknown_Release(self->exception);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return refs;
}

/* A copy the caller owns, or E_OUTOFMEMORY when there is text and no room for it. */
static HRESULT give(BSTR text, BSTR *out)
{
	if (!out)
		return E_POINTER;
	*out = text ? SysAllocStringLen(text, SysStringLen(text)) : NULL;
	return text && !*out ? E_OUTOFMEMORY : S_OK;
}

static HRESULT WINAPI restricted_query(face *iface, REFIID iid, void **out) { return query(from_restricted(iface), iid, out); }
static ULONG WINAPI restricted_reference(face *iface) { return InterlockedIncrement(&from_restricted(iface)->refs); }
static ULONG WINAPI restricted_release(face *iface) { return release(from_restricted(iface)); }

static HRESULT WINAPI restricted_details(face *iface, BSTR *description, HRESULT *code, BSTR *message, BSTR *capability)
{
	restricted_error *self = from_restricted(iface);
	if (!description || !code || !message || !capability)
		return E_POINTER;
	*code = self->code;
	*capability = NULL;
	if (FAILED(give(self->description, description)))
		return E_OUTOFMEMORY;
	if (FAILED(give(self->message, message))) {
		SysFreeString(*description);
		*description = NULL;
		return E_OUTOFMEMORY;
	}
	return S_OK;
}

/* No reference to where the error was raised is kept. */
static HRESULT WINAPI restricted_reference_text(face *iface, BSTR *out) { return give(NULL, out); }

static const void *const restricted_vtbl[] = {restricted_query, restricted_reference, restricted_release, restricted_details,
	restricted_reference_text};

static HRESULT WINAPI language_query(face *iface, REFIID iid, void **out) { return query(from_language(iface), iid, out); }
static ULONG WINAPI language_reference(face *iface) { return InterlockedIncrement(&from_language(iface)->refs); }
static ULONG WINAPI language_release(face *iface) { return release(from_language(iface)); }

static HRESULT WINAPI language_exception(face *iface, IUnknown **out)
{
	restricted_error *self = from_language(iface);
	if (!out)
		return E_POINTER;
	if ((*out = self->exception))
		IUnknown_AddRef(self->exception);
	return S_OK;
}

static const void *const language_vtbl[] = {language_query, language_reference, language_release, language_exception};

static INIT_ONCE slot_once = INIT_ONCE_STATIC_INIT;
static DWORD slot = TLS_OUT_OF_INDEXES;

static BOOL CALLBACK make_slot(INIT_ONCE *once, void *parameter, void **context)
{
	slot = TlsAlloc();
	return slot != TLS_OUT_OF_INDEXES;
}

/* The thread's error becomes `error`, any IRestrictedErrorInfo, whose reference the slot now holds. */
static void keep(IUnknown *error)
{
	if (!InitOnceExecuteOnce(&slot_once, make_slot, NULL, NULL)) {
		if (error)
			IUnknown_Release(error);
		return;
	}
	IUnknown *old = TlsGetValue(slot);
	TlsSetValue(slot, error);
	if (old)
		IUnknown_Release(old);
}

void shell_trace(const char *line);

static BOOL originate(HRESULT code, UINT32 length, const WCHAR *message, IUnknown *exception)
{
	if (SUCCEEDED(code))
		return FALSE;
	restricted_error *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	if (!self)
		return FALSE;
	self->restricted.vtbl = restricted_vtbl;
	self->language.vtbl = language_vtbl;
	self->refs = 1;
	self->code = code;
	WCHAR *system = NULL;
	if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, (DWORD)code, 0,
			(WCHAR *)&system, 0, NULL)) {
		self->description = SysAllocString(system);
		LocalFree(system);
	}
	if (length)
		self->message = SysAllocStringLen(message, length);
	if ((self->exception = exception))
		IUnknown_AddRef(exception);
	char line[160];
	int at = wsprintfA(line, "winrt: error %08lx originated", (unsigned long)code);
	for (UINT32 index = 0; index < length && at < (int)sizeof line - 3; ++index) {
		if (!index) {
			line[at++] = ':';
			line[at++] = ' ';
		}
		line[at++] = message[index] < 0x80 ? (char)message[index] : '?';
	}
	line[at] = 0;
	shell_trace(line);
	keep((IUnknown *)&self->restricted);
	return TRUE;
}

BOOL WINAPI RoOriginateErrorW(HRESULT code, UINT length, const WCHAR *message)
{
	return originate(code, message ? (length ? length : (UINT)lstrlenW(message)) : 0, message, NULL);
}

BOOL WINAPI RoOriginateError(HRESULT code, HSTRING message)
{
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(message, &length);
	return originate(code, length, text, NULL);
}

BOOL WINAPI RoOriginateLanguageException(HRESULT code, HSTRING message, IUnknown *exception)
{
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(message, &length);
	return originate(code, length, text, exception);
}

HRESULT WINAPI GetRestrictedErrorInfo(void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!InitOnceExecuteOnce(&slot_once, make_slot, NULL, NULL))
		return S_FALSE;
	if (!(*out = TlsGetValue(slot)))
		return S_FALSE;
	TlsSetValue(slot, NULL);
	return S_OK;
}

HRESULT WINAPI SetRestrictedErrorInfo(IUnknown *info)
{
	if (info)
		IUnknown_AddRef(info);
	keep(info);
	return S_OK;
}

void WINAPI RoClearError(void)
{
	keep(NULL);
}

/* How the process reports the errors it originates, the RO_ERROR_REPORTING flags: through SetErrorInfo until told otherwise. */
static LONG reporting_flags = 4;

HRESULT WINAPI RoGetErrorReportingFlags(UINT32 *flags)
{
	if (!flags)
		return E_POINTER;
	*flags = (UINT32)InterlockedCompareExchange(&reporting_flags, 0, 0);
	return S_OK;
}

HRESULT WINAPI RoSetErrorReportingFlags(UINT32 flags)
{
	InterlockedExchange(&reporting_flags, (LONG)flags);
	return S_OK;
}

/* A failure passed on as another one: the thread's error is of the new result from then on, with the message given for it. */
BOOL WINAPI RoTransformErrorW(HRESULT before, HRESULT after, UINT length, const WCHAR *message)
{
	return before == after || (SUCCEEDED(before) && SUCCEEDED(after)) ? FALSE : RoOriginateErrorW(after, length, message);
}

BOOL WINAPI RoTransformError(HRESULT before, HRESULT after, HSTRING message)
{
	return before == after || (SUCCEEDED(before) && SUCCEEDED(after)) ? FALSE : RoOriginateError(after, message);
}

/* The result an error of the thread was kept for. */
static BOOL kept_for(IUnknown *error, HRESULT code)
{
	BSTR description = NULL, message = NULL, capability = NULL;
	HRESULT kept = S_OK;
	face *restricted;
	if (!error || FAILED(IUnknown_QueryInterface(error, &iid_restricted, (void **)&restricted)))
		return FALSE;
	const details_method details = (details_method)restricted->vtbl[3];
	const HRESULT result = details(restricted, &description, &kept, &message, &capability);
	SysFreeString(description);
	SysFreeString(message);
	SysFreeString(capability);
	IUnknown_Release((IUnknown *)restricted);
	return SUCCEEDED(result) && kept == code;
}

/* Takes the thread's error when it is of this result, else makes one of it; the thread is left without one. */
HRESULT WINAPI RoGetMatchingRestrictedErrorInfo(HRESULT code, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!InitOnceExecuteOnce(&slot_once, make_slot, NULL, NULL) || (!kept_for(TlsGetValue(slot), code) && !RoOriginateErrorW(code, 0, NULL)))
		return S_FALSE;
	return GetRestrictedErrorInfo(out);
}

/* The context of an error is in the error the thread keeps, which is made here when there is none of this result. */
HRESULT WINAPI RoCaptureErrorContext(HRESULT code)
{
	if (SUCCEEDED(code) || !InitOnceExecuteOnce(&slot_once, make_slot, NULL, NULL))
		return S_OK;
	if (!kept_for(TlsGetValue(slot), code))
		RoOriginateErrorW(code, 0, NULL);
	return S_OK;
}

/* Errors are followed from call to call only for a debugger. */
BOOL WINAPI IsErrorPropagationEnabled(void)
{
	return FALSE;
}

/* An event handler that failed and an error nobody handled are told to the application's own listener, which does not exist outside a
 * packaged application; the trace names them. */
HRESULT WINAPI RoReportFailedDelegate(IUnknown *delegate, IUnknown *info)
{
	if (!delegate || !info)
		return E_INVALIDARG;
	shell_trace("winrt: an event handler failed");
	return S_OK;
}

HRESULT WINAPI RoReportUnhandledError(IUnknown *info)
{
	if (!info)
		return E_INVALIDARG;
	shell_trace("winrt: an error was not handled");
	return S_OK;
}
