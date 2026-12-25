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
