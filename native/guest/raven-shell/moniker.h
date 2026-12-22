/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the system's monikers. They are one kind of object that knows which of them it is; a composite holds the others in
 * a row, never another composite. */
#pragma once

#include <windows.h>
#include <ole2.h>

typedef enum { KIND_COMPOSITE = 1, KIND_FILE, KIND_ANTI, KIND_ITEM, KIND_POINTER, KIND_CLASS = 7, KIND_NEW = 100 } moniker_kind;

typedef struct {
	IMoniker iface;
	LONG refs;
	moniker_kind kind;
	WCHAR *delimiter, *text; /* what stands before an item, and the item or the path */
	CLSID clsid;             /* the class of a class moniker, and of the one that makes a new object */
	IUnknown *object;        /* what a pointer moniker points at */
	IMoniker **parts;        /* of a composite, which holds a reference to each */
	ULONG count;
} moniker;

extern const IMonikerVtbl raven_moniker_table;

/* The moniker behind an interface when it is one of these, or nothing. */
moniker *raven_moniker_of(IMoniker *iface);
HRESULT raven_new_moniker(moniker_kind kind, const WCHAR *delimiter, const WCHAR *text, REFCLSID clsid, IUnknown *object, IMoniker **out);
/* The composite of monikers in a row: nothing for none, and the moniker itself for one. */
HRESULT raven_compose(IMoniker *const *parts, ULONG count, IMoniker **out);
/* The enumerator of a row of monikers, which starts at one of them (see rot.c). */
HRESULT raven_list_monikers(IMoniker **items, ULONG count, ULONG at, IEnumMoniker **out);

HRESULT raven_bind_object(moniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out);
HRESULT raven_bind_storage(moniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out);
HRESULT raven_moniker_running(moniker *self, IBindCtx *context, IMoniker *left, IMoniker *newly);
HRESULT raven_moniker_changed(moniker *self, IBindCtx *context, IMoniker *left, FILETIME *out);
HRESULT raven_moniker_parse(moniker *self, IBindCtx *context, IMoniker *left, LPOLESTR name, ULONG *eaten, IMoniker **out);
HRESULT raven_moniker_load(moniker *self, IStream *stream);
HRESULT raven_moniker_save(moniker *self, IStream *stream);
