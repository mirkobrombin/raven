/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filters and devices that are known by category, as the graph and devenum.dll go through them. */
#pragma once

#include "quartz.h"

/* A filter that comes with the runtime, which no installer has to register. */
typedef struct {
	const GUID *category, *identity;
	const WCHAR *instance, *name;
	DWORD merit;
} known_filter;
const known_filter *known_filters(ULONG *count);

/* The key of a category's instances under HKEY_CLASSES_ROOT, with one of them when it is named. */
void key_of(REFGUID category, const WCHAR *instance, WCHAR out[256]);

/* The name of one filter: "@device:sw:", its category and its instance. `known` is NULL for one that was registered. */
HRESULT make_moniker(REFGUID category, const WCHAR *instance, const known_filter *known, IMoniker **out);
/* A name in that form, as a program kept it. */
HRESULT parse_moniker(const WCHAR *text, IMoniker **out);
/* Takes over the references of the monikers and the list itself, which is from LocalAlloc. */
HRESULT list_monikers(IMoniker **monikers, ULONG count, IEnumMoniker **out);
/* All filters of a category; the caller owns the list and its references. */
HRESULT gather(REFGUID category, IMoniker ***out, ULONG *count);
/* A value of the filter, as its property bag gives it. */
HRESULT read_value(IMoniker *moniker, const WCHAR *name, VARIANT *out);

/* The result that stands for the answer of a registry function; the macro of the headers would call the function more than once. */
static inline HRESULT registry_result(LONG error) { return HRESULT_FROM_WIN32(error); }
