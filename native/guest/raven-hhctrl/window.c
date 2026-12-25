/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: the help window, with its buttons, the contents, the index and the search beside the page. */
#include "hhctrl.h"

#define PARENT_CLASS L"HH Parent"
#define CHILD_CLASS L"HH Child"
#define PROPERTY L"RavenHelp"

enum { GAP = 5, EDGE = 6 };
enum { ID_TABS = 100, ID_TREE, ID_INDEX_WORD, ID_INDEX_LIST, ID_INDEX_SHOW, ID_SEARCH_WORD, ID_SEARCH_LIST, ID_SEARCH_GO };

static help_window *windows;

static help_window *of(HWND handle) { return (help_window *)GetPropW(handle, PROPERTY); }

help_window *find_window(const WCHAR *type)
{
	help_window *one;
	for (one = windows; one; one = one->next)
		if (!type || !*type || (one->type && !lstrcmpiW(one->type->wide.pszType, type)))
			return one;
	return NULL;
}

/* ---- telling the program ---- */

static LRESULT tell(help_window *self, UINT code, const WCHAR *address, int action)
{
	const HWND caller = self->type->wide.hwndCaller;
	union {
		HHN_NOTIFY page;
		HHNTRACK track;
	} about = {{{0}}};
	char *const plain = address ? narrow(address) : NULL;
	LRESULT answer = 0;
	about.page.hdr.hwndFrom = self->handle;
	about.page.hdr.idFrom = self->type->wide.idNotify;
	about.page.hdr.code = code;
	about.page.pszUrl = plain;
	if (code == HHN_TRACK) {
		about.track.idAction = action;
		about.track.phhWinType = &self->type->plain;
	}
	if (self->type->wide.idNotify && IsWindow(caller))
		answer = SendMessageW(caller, WM_NOTIFY, self->type->wide.idNotify, (LPARAM)&about);
	release_memory(plain);
	return answer;
}

/* ---- going to pages ---- */

static void go(help_window *self, const WCHAR *topic)
{
	WCHAR *const whole = topic_address(self->book, topic);
	const BSTR address = SysAllocString(whole);
	if (address && self->browser)
		IWebBrowser2_Navigate(self->browser, address, NULL, NULL, NULL, NULL);
	SysFreeString(address);
	release_memory(whole);
}

static HTREEITEM next_item(HWND tree, HTREEITEM item)
{
	HTREEITEM next = TreeView_GetChild(tree, item);
	while (item && !next) {
		next = TreeView_GetNextSibling(tree, item);
		item = TreeView_GetParent(tree, item);
	}
	return next;
}

BOOL sync_contents(help_window *self, const WCHAR *address)
{
	const int plain = StrCSpnW(address, L"#");
	HTREEITEM item, loose = NULL;
	for (item = TreeView_GetRoot(self->tree); item; item = next_item(self->tree, item)) {
		TVITEMW about = {TVIF_PARAM | TVIF_HANDLE, item};
		WCHAR *whole;
		TreeView_GetItem(self->tree, &about);
		if (about.lParam >= self->contents.count || !self->contents.entries[about.lParam].pages)
			continue;
		whole = topic_address(self->book, self->contents.entries[about.lParam].pages);
		if (whole && !lstrcmpiW(whole, address)) {
			release_memory(whole);
			loose = item;
			break;
		}
		if (whole && !loose && StrCSpnW(whole, L"#") == plain && !StrCmpNIW(whole, address, plain))
			loose = item;
		release_memory(whole);
	}
	if (!loose)
		return FALSE;
	self->quiet = TRUE;
	TreeView_SelectItem(self->tree, loose);
	TreeView_EnsureVisible(self->tree, loose);
	self->quiet = FALSE;
	return TRUE;
}

void went_to(help_window *self, const WCHAR *address)
{
	WCHAR *plain;
	if (self->type->wide.fsWinProperties & HHWIN_PROP_AUTO_SYNC || !(self->type->wide.fsValidMembers & HHWIN_PARAM_PROPERTIES))
		sync_contents(self, address);
	if (self->type->wide.fsWinProperties & HHWIN_PROP_CHANGE_TITLE) {
		BSTR name = NULL;
		if (SUCCEEDED(IWebBrowser2_get_LocationName(self->browser, &name)) && name && *name)
			SetWindowTextW(self->handle, name);
		SysFreeString(name);
	}
	if ((plain = copy_text(address)))
		tell(self, HHN_NAVCOMPLETE, plain, 0);
	release_memory(plain);
}

typedef struct {
	const WCHAR *pages, *titles, *chosen;
} choice;

static INT_PTR CALLBACK choice_proc(HWND dialog, UINT message, WPARAM word, LPARAM value)
{
	choice *const self = (choice *)GetWindowLongPtrW(dialog, DWLP_USER);
	const HWND list = GetDlgItem(dialog, 100);
	if (message == WM_INITDIALOG) {
		const WCHAR *title = ((choice *)value)->titles;
		SetWindowLongPtrW(dialog, DWLP_USER, value);
		for (; title && *title; title += lstrlenW(title) + 1)
			SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)title);
		SendMessageW(list, LB_SETCURSEL, 0, 0);
		return TRUE;
	}
	if (message != WM_COMMAND)
		return FALSE;
	if (LOWORD(word) == IDOK || (LOWORD(word) == 100 && HIWORD(word) == LBN_DBLCLK)) {
		LRESULT index = SendMessageW(list, LB_GETCURSEL, 0, 0);
		const WCHAR *page = self->pages;
		if (index < 0)
			return TRUE;
		while (index-- && *page)
			page += lstrlenW(page) + 1;
		self->chosen = *page ? page : NULL;
		EndDialog(dialog, IDOK);
	} else if (LOWORD(word) == IDCANCEL) {
		EndDialog(dialog, IDCANCEL);
	}
	return TRUE;
}

static WORD *put_words(WORD *at, const WCHAR *text)
{
	while ((*at++ = *text++))
		;
	return at;
}
