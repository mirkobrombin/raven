/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell automation component: Shell.Application itself. */
#include "shelldisp.h"

typedef struct {
	thing base;
} shell;

static HRESULT WINAPI shell_Application(shell *self, IDispatch **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = (IDispatch *)self;
	thing_AddRef(self);
	return S_OK;
}

/* ---- folders ---- */

static HRESULT WINAPI shell_NameSpace(shell *self, VARIANT which, IDispatch **out)
{
	place *where;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	where = place_of(&which);
	if (!where || (!where->folder && !where->archive)) {
		place_free(where);
		return S_FALSE;
	}
	return folder_create(where, out);
}

static HRESULT WINAPI shell_BrowseForFolder(shell *self, LONG window, BSTR title, LONG options, VARIANT root, IDispatch **out)
{
	place *const top = place_of(&root);
	BROWSEINFOW request = {.hwndOwner = (HWND)(LONG_PTR)window, .lpszTitle = title ? title : L"", .ulFlags = (UINT)options};
	WCHAR *const path = top ? place_path(top) : NULL;
	PIDLIST_ABSOLUTE chosen;
	IShellItem *item;
	place *where = NULL;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	request.pidlRoot = path ? ILCreateFromPathW(path) : NULL;
	chosen = SHBrowseForFolderW(&request);
	ILFree((PIDLIST_RELATIVE)request.pidlRoot);
	release_memory(path);
	place_free(top);
	if (!chosen)
		return S_FALSE;
	if (SUCCEEDED(SHCreateItemFromIDList(chosen, &IID_IShellItem, (void **)&item))) {
		where = place_from(item);
		IShellItem_Release(item);
	}
	ILFree(chosen);
	return where ? folder_create(where, out) : S_FALSE;
}

static HRESULT open_folder(const VARIANT *which, const WCHAR *verb)
{
	place *const where = place_of(which);
	if (!where)
		return S_FALSE;
	run_verb(where, verb, NULL);
	place_free(where);
	return S_OK;
}

static HRESULT WINAPI shell_Open(shell *self, VARIANT which) { return open_folder(&which, L"open"); }
static HRESULT WINAPI shell_Explore(shell *self, VARIANT which) { return open_folder(&which, L"explore"); }
static HRESULT WINAPI shell_Windows(shell *self, IDispatch **out) { return out ? windows_create(out) : E_INVALIDARG; }

/* ---- windows ---- */

static HWND lowered[256];
static int lowered_count;

static BOOL CALLBACK lower_window(HWND window, LPARAM context)
{
	if (IsWindowVisible(window) && !IsIconic(window) && GetWindowLongW(window, GWL_STYLE) & WS_MINIMIZEBOX && lowered_count < (int)ARRAYSIZE(lowered)) {
		lowered[lowered_count++] = window;
		ShowWindowAsync(window, SW_MINIMIZE);
	}
	return TRUE;
}

static HRESULT WINAPI shell_MinimizeAll(shell *self)
{
	lowered_count = 0;
	EnumWindows(lower_window, 0);
	return S_OK;
}
