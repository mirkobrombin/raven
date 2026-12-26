/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: the update agent as setups and scripts ask it. The system's updates are the host's business, so a search looks at what it was
 * asked and finds nothing to install; what programs set on the objects is kept, and the services they add are in the registry where Windows has them. */
#ifndef RAVEN_WUAPI_H
#define RAVEN_WUAPI_H

#ifndef UNICODE
#define UNICODE
#endif
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <wuapi.h>
#include <wuerror.h>
#include <shlwapi.h>
#include "../raven-dual/dual.h"
#include "guids.h"
#include "members.h"

/* The methods of an object that all take the same: a value kept in it, given out or set. */
#define KEEPS_FLAG(type, name, field) \
	static HRESULT WINAPI type##_get_##name(type *self, VARIANT_BOOL *out) { return out ? (*out = self->field, S_OK) : E_POINTER; } \
	static HRESULT WINAPI type##_put_##name(type *self, VARIANT_BOOL value) { return self->field = value ? VARIANT_TRUE : VARIANT_FALSE, S_OK; }
#define KEEPS_TEXT(type, name, field) \
	static HRESULT WINAPI type##_get_##name(type *self, BSTR *out) { return copy_text(out, self->field); } \
	static HRESULT WINAPI type##_put_##name(type *self, BSTR value) { return set_text(&self->field, value); }
#define KEEPS_OBJECT(type, name, field) \
	static HRESULT WINAPI type##_get_##name(type *self, IDispatch **out) { return copy_object(out, self->field); } \
	static HRESULT WINAPI type##_put_##name(type *self, IDispatch *value) { return set_object(&self->field, value); }

/* ---- values.c ---- */

/* A text or an object for the caller, who may have been given none before. */
HRESULT copy_text(BSTR *out, BSTR text);
HRESULT set_text(BSTR *place, BSTR text);
HRESULT copy_object(IDispatch **out, IDispatch *object);
HRESULT set_object(IDispatch **place, IDispatch *object);
/* A new object of a kind, for the caller. */
HRESULT give_new(void *object, IDispatch **out);
/* The identifier of a service as Windows writes it, without braces. */
HRESULT read_service(BSTR text, WCHAR out[37]);

/* ---- lists.c ---- */

typedef enum { LIST_UPDATES, LIST_STRINGS, LIST_FIXED } list_kind;
typedef struct list list;
/* A list that programs may change unless it is fixed; iid is what one that only tells its items answers to. */
list *list_new(list_kind kind, BOOL fixed, const IID *iid);
/* The object is the list's from now on. */
HRESULT list_take(list *self, IDispatch *object);
HRESULT list_count(IDispatch *object, LONG *out);
HRESULT updates_create(IDispatch **out);
HRESULT strings_create(IDispatch **out);

/* ---- proxy.c ---- */

HRESULT proxy_create(IDispatch **out);

/* ---- criteria.c ---- */

/* Whether a search may be asked this. */
BOOL criteria_read(const WCHAR *text);

/* ---- searcher.c ---- */

HRESULT searcher_new(BSTR client, IDispatch **out);
HRESULT searcher_create(IDispatch **out);
/* The updates installed or removed so far, of which there are none. */
HRESULT history_query(LONG start, LONG count, IDispatch **out);

/* ---- installer.c ---- */

HRESULT downloader_new(BSTR client, IDispatch **out);
HRESULT downloader_create(IDispatch **out);
HRESULT installer_new(BSTR client, IDispatch **out);
HRESULT installer_create(IDispatch **out);

/* ---- session.c ---- */

HRESULT session_create(IDispatch **out);

/* ---- automatic.c ---- */

#define UPDATE_KEY L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WindowsUpdate"
HRESULT automatic_create(IDispatch **out);
HRESULT system_create(IDispatch **out);
HRESULT agent_create(IDispatch **out);

/* ---- services.c ---- */

HRESULT manager_new(BSTR client, IDispatch **out);
HRESULT manager_create(IDispatch **out);

#endif
