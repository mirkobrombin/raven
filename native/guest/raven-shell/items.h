/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what shell items, item id lists and the data objects made of files share. The names of shell32, shlwapi and ole32
 * are declared as the component's own, so those it has are called without an import. */
#pragma once

#define _SHELL32_
#define _SHLWAPI_
#define _OLE32_
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include "shell.h"

/* The path a list leads to from a base folder, which is empty for the desktop. */
BOOL raven_list_path(const WCHAR *base, PCUIDLIST_RELATIVE list, WCHAR *out, UINT capacity);
/* A folder of the file system, or the desktop for an empty path. */
HRESULT raven_folder(const WCHAR *path, REFIID iid, void **out);
HRESULT raven_item_from_path(const WCHAR *path, REFIID iid, void **out);
HRESULT raven_item_path(IShellItem *item, WCHAR *out);
/* What an item gives access to: its folder, its bytes, what is in it or a data object that names it. */
HRESULT raven_bind_item(const WCHAR *path, REFGUID handler, REFIID iid, void **out);
/* An array that takes its own references on the items. */
HRESULT raven_item_array(IShellItem *const *items, DWORD count, REFIID iid, void **out);

/* Paths collected one after the other, each with its null. */
typedef struct {
	WCHAR *text;
	SIZE_T length, room;
	UINT count;
} PathList;

BOOL raven_add_path(PathList *list, const WCHAR *path);
/* A data object of files, which takes the list over; the inner object answers for the formats it does not have. */
HRESULT raven_files_object(PathList *paths, IDataObject *inner, REFIID iid, void **out);
/* The enumerator of formats of the clipboard's data object. */
HRESULT raven_enum_formats(const FORMATETC *formats, ULONG count, IEnumFORMATETC **out);
/* A function of shell32 that another part of the runtime answers. */
void *raven_system_call(const char *name);
/* SHGetPathFromIDListW, which is the host's. */
BOOL raven_path_of_list(PCIDLIST_ABSOLUTE list, WCHAR *path);

/* Calls of shell32 that the public headers leave out. */
DWORD WINAPI DoEnvironmentSubstA(LPSTR text, UINT room);
BOOL WINAPI IsLFNDriveA(LPCSTR path);
PIDLIST_ABSOLUTE WINAPI SHSimpleIDListFromPath(PCWSTR path);
