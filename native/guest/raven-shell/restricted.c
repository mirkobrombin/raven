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

