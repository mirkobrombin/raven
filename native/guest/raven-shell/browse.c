/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: SHBrowseForFolder. The folder is chosen in the file dialog, which runs apart from the program, so the program's
 * callback talks to a window of its own that stands for the dialog: what it sets there before the dialog shows is where the dialog opens. */
#include "items.h"

typedef struct {
	WCHAR selected[MAX_PATH];
	WCHAR label[32];
} BrowseState;

static LRESULT CALLBACK browse_window(HWND window, UINT message, WPARAM wide, LPARAM value)
{
	BrowseState *state = (BrowseState *)GetWindowLongPtrW(window, GWLP_USERDATA);
	if (!state)
		return DefWindowProcW(window, message, wide, value);
	switch (message) {
	case BFFM_SETSELECTIONA:
	case BFFM_SETSELECTIONW:
		/* A path in the caller's characters, or a list. */
		if (!value)
			state->selected[0] = 0;
		else if (!wide)
			raven_list_path(L"", (PCUIDLIST_RELATIVE)value, state->selected, MAX_PATH);
		else if (message == BFFM_SETSELECTIONW)
			copy_text(state->selected, MAX_PATH, (const WCHAR *)value);
		else
			MultiByteToWideChar(CP_ACP, 0, (const char *)value, -1, state->selected, MAX_PATH);
		return 0;
	case BFFM_SETOKTEXT:
		if (value)
			copy_text(state->label, 32, (const WCHAR *)value);
		return 0;
	case BFFM_SETSTATUSTEXTA:
	case BFFM_SETSTATUSTEXTW:
	case BFFM_ENABLEOK:
	case BFFM_SETEXPANDED: return 0;
	}
	return DefWindowProcW(window, message, wide, value);
}

static HWND make_window(HWND owner, BrowseState *state)
{
	static const WCHAR name[] = L"RavenBrowseForFolder";
	WNDCLASSW class = {0};
	HWND window;
	class.lpfnWndProc = browse_window;
	class.hInstance = GetModuleHandleW(NULL);
	class.lpszClassName = name;
	RegisterClassW(&class);
	window = CreateWindowExW(0, name, NULL, WS_POPUP, 0, 0, 0, 0, owner, NULL, class.hInstance, NULL);
	if (window)
		SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)state);
	return window;
}

static PIDLIST_ABSOLUTE browse(HWND owner, PCIDLIST_ABSOLUTE root, const WCHAR *title, BFFCALLBACK callback, LPARAM data, WCHAR *name)
{
	DialogState *dialog = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *dialog);
	BrowseState state = {L"", L""};
	PIDLIST_ABSOLUTE chosen = NULL;
	HWND window;
	if (!dialog)
		return NULL;
	if (root)
		raven_list_path(L"", (PCUIDLIST_RELATIVE)root, state.selected, MAX_PATH);
	window = make_window(owner, &state);
	if (callback && window)
		callback(window, BFFM_INITIALIZED, 0, data);
	dialog->options = FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
	/* A folder chosen here is as often one to write into, which the program could not be told apart from one to read. */
	dialog->writable = TRUE;
	copy_text(dialog->title, ARRAYSIZE(dialog->title), title);
	copy_text(dialog->ok_label, ARRAYSIZE(dialog->ok_label), state.label);
	copy_text(dialog->dir, MAX_PATH, state.selected);
	if (run_dialog(owner, dialog) && dialog->result[0])
		chosen = ILCreateFromPathW(dialog->result);
	if (chosen) {
		if (callback && window)
			callback(window, BFFM_SELCHANGED, (LPARAM)chosen, data);
		copy_text(name, MAX_PATH, file_part(dialog->result));
		/* The root of a drive has no name of its own. */
		if (!name[0])
			copy_text(name, MAX_PATH, dialog->result);
	}
	if (window)
		DestroyWindow(window);
	HeapFree(GetProcessHeap(), 0, dialog);
	return chosen;
}

PIDLIST_ABSOLUTE WINAPI SHBrowseForFolderW(LPBROWSEINFOW request)
{
	WCHAR name[MAX_PATH];
	PIDLIST_ABSOLUTE chosen = request ? browse(request->hwndOwner, request->pidlRoot, request->lpszTitle, request->lpfn, request->lParam, name) : NULL;
	if (chosen && request->pszDisplayName)
		copy_text(request->pszDisplayName, MAX_PATH, name);
	if (chosen)
		request->iImage = ICON_FOLDER;
	return chosen;
}

PIDLIST_ABSOLUTE WINAPI SHBrowseForFolderA(LPBROWSEINFOA request)
{
	WCHAR name[MAX_PATH], title[128] = L"";
	PIDLIST_ABSOLUTE chosen;
	if (!request)
		return NULL;
	if (request->lpszTitle && !MultiByteToWideChar(CP_ACP, 0, request->lpszTitle, -1, title, ARRAYSIZE(title)))
		title[ARRAYSIZE(title) - 1] = 0;
	chosen = browse(request->hwndOwner, request->pidlRoot, title, request->lpfn, request->lParam, name);
	if (chosen && request->pszDisplayName)
		WideCharToMultiByte(CP_ACP, 0, name, -1, request->pszDisplayName, MAX_PATH, NULL, NULL);
	if (chosen)
		request->iImage = ICON_FOLDER;
	return chosen;
}
