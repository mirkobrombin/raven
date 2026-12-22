/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the registry says of a COM class, shared by the calls that activate classes and those that describe them. */
#pragma once

#include <windows.h>
#include <objbase.h>

/* The key of a class: "CLSID\{XXXXXXXX-...}" followed by a subkey. */
void raven_class_key(REFCLSID clsid, const WCHAR *subkey, WCHAR *key);
/* A value of a key under HKEY_CLASSES_ROOT, the default one without a name, with environment variables expanded; FALSE when there is
 * none. */
BOOL raven_class_value(const WCHAR *key, const WCHAR *name, WCHAR *value, DWORD capacity);
/* Text for the caller to free with CoTaskMemFree. */
HRESULT raven_task_text(const WCHAR *text, LPOLESTR *out);
/* The enumerators of a copy of formats, and of connections, which need not have a listener. */
HRESULT raven_enum_formats(const FORMATETC *formats, ULONG count, IEnumFORMATETC **out);
HRESULT raven_enum_connections(STATDATA *rows, ULONG count, IEnumSTATDATA **out);
