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

static WORD *put_item(WORD *at, WORD id, WORD kind, DWORD style, short x, short y, short width, short height, const WCHAR *text)
{
	DLGITEMTEMPLATE *item;
	at = (WORD *)(((ULONG_PTR)at + 3) & ~(ULONG_PTR)3);
	item = (DLGITEMTEMPLATE *)at;
	item->style = style | WS_CHILD | WS_VISIBLE;
	item->dwExtendedStyle = 0;
	item->x = x;
	item->y = y;
	item->cx = width;
	item->cy = height;
	item->id = id;
	at = (WORD *)(item + 1);
	*at++ = 0xffff;
	*at++ = kind;
	at = put_words(at, text);
	*at++ = 0;
	return at;
}

const WCHAR *choose_page(HWND owner, const WCHAR *pages, const WCHAR *titles)
{
	enum { BUTTON = 0x80, LISTBOX = 0x83 };
	choice made = {pages, titles};
	DWORD room[256] = {0};
	DLGTEMPLATE *const about = (DLGTEMPLATE *)room;
	WORD *at = (WORD *)(about + 1);
	/* One page needs no question. */
	if (pages && *pages && !pages[lstrlenW(pages) + 1])
		return pages;
	about->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
	about->cdit = 3;
	about->cx = 220;
	about->cy = 130;
	*at++ = 0;
	*at++ = 0;
	at = put_words(at, L"Topics Found");
	*at++ = 8;
	at = put_words(at, L"MS Shell Dlg");
	at = put_item(at, 100, LISTBOX, WS_BORDER | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 7, 7, 206, 96, L"");
	at = put_item(at, IDOK, BUTTON, BS_DEFPUSHBUTTON | WS_TABSTOP, 109, 110, 50, 14, L"Display");
	put_item(at, IDCANCEL, BUTTON, BS_PUSHBUTTON | WS_TABSTOP, 163, 110, 50, 14, L"Cancel");
	DialogBoxIndirectParamW(module, about, owner, choice_proc, (LPARAM)&made);
	return made.chosen;
}

static void show_entry(help_window *self, const listing *from, LRESULT index)
{
	const WCHAR *page;
	if (index < 0 || index >= from->count || !from->entries[index].pages)
		return;
	page = from->entries[index].titles ? choose_page(self->handle, from->entries[index].pages, from->entries[index].titles) : from->entries[index].pages;
	if (page)
		go(self, page);
}

/* ---- the lists beside the page ---- */

static void fill_tree(help_window *self)
{
	HTREEITEM parents[32] = {TVI_ROOT};
	int index;
	SendMessageW(self->tree, WM_SETREDRAW, FALSE, 0);
	TreeView_DeleteAllItems(self->tree);
	for (index = 0; index < self->contents.count; ++index) {
		const entry *const one = &self->contents.entries[index];
		const int depth = min(one->depth, (int)ARRAYSIZE(parents) - 2);
		TVINSERTSTRUCTW made = {0};
		made.hParent = parents[depth] ? parents[depth] : TVI_ROOT;
		made.hInsertAfter = TVI_LAST;
		made.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
		made.item.pszText = one->name;
		made.item.lParam = index;
		made.item.cChildren = index + 1 < self->contents.count && self->contents.entries[index + 1].depth > one->depth;
		parents[depth + 1] = TreeView_InsertItem(self->tree, &made);
	}
	SendMessageW(self->tree, WM_SETREDRAW, TRUE, 0);
}

static void fill_list(HWND list, const listing *from, BOOL nested)
{
	int index;
	SendMessageW(list, WM_SETREDRAW, FALSE, 0);
	SendMessageW(list, LB_RESETCONTENT, 0, 0);
	for (index = 0; index < from->count; ++index) {
		WCHAR line[300];
		const int depth = nested ? min(from->entries[index].depth, 10) : 0;
		wnsprintfW(line, ARRAYSIZE(line), L"%*s%s", depth * 3, L"", from->entries[index].name);
		SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)line);
	}
	SendMessageW(list, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(list, NULL, TRUE);
}

/* The index goes along with what is typed. */
static void follow_word(help_window *self)
{
	WCHAR word[200];
	const int length = GetWindowTextW(self->index_word, word, ARRAYSIZE(word));
	int index;
	for (index = 0; length && index < self->index.count; ++index)
		if (!StrCmpNIW(self->index.entries[index].name, word, length)) {
			SendMessageW(self->index_list, LB_SETTOPINDEX, index, 0);
			SendMessageW(self->index_list, LB_SETCURSEL, index, 0);
			return;
		}
}

static void search(help_window *self)
{
	WCHAR words[300];
	const HCURSOR before = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
	GetWindowTextW(self->search_word, words, ARRAYSIZE(words));
	clear_list(&self->found);
	find_words(self->book, words, FALSE, &self->found);
	fill_list(self->search_list, &self->found, FALSE);
	SetCursor(before);
	if (!self->found.count)
		MessageBoxW(self->handle, L"No topics found.", L"HTML Help", MB_OK | MB_ICONINFORMATION);
	else
		SendMessageW(self->search_list, LB_SETCURSEL, 0, 0);
}

static void place_tab(help_window *self)
{
	RECT box;
	int width, height;
	const BOOL contents = self->tab == TAB_CONTENTS, index = self->tab == TAB_INDEX, searching = self->tab == TAB_SEARCH;
	GetClientRect(self->navigation, &box);
	MoveWindow(self->tabs, 0, 0, box.right, box.bottom, TRUE);
	TabCtrl_AdjustRect(self->tabs, FALSE, &box);
	InflateRect(&box, -EDGE, -EDGE);
	width = max(box.right - box.left, 0);
	height = max(box.bottom - box.top, 0);
	MoveWindow(self->tree, box.left, box.top, width, height, TRUE);
	MoveWindow(self->index_word, box.left, box.top, width, 22, TRUE);
	MoveWindow(self->index_list, box.left, box.top + 28, width, max(height - 60, 0), TRUE);
	MoveWindow(self->index_show, box.right - 80, box.bottom - 24, 80, 24, TRUE);
	MoveWindow(self->search_word, box.left, box.top, max(width - 86, 0), 22, TRUE);
	MoveWindow(self->search_go, box.right - 80, box.top - 1, 80, 24, TRUE);
	MoveWindow(self->search_list, box.left, box.top + 28, width, max(height - 28, 0), TRUE);
	ShowWindow(self->tree, contents ? SW_SHOW : SW_HIDE);
	ShowWindow(self->index_word, index ? SW_SHOW : SW_HIDE);
	ShowWindow(self->index_list, index ? SW_SHOW : SW_HIDE);
	ShowWindow(self->index_show, index ? SW_SHOW : SW_HIDE);
	ShowWindow(self->search_word, searching ? SW_SHOW : SW_HIDE);
	ShowWindow(self->search_go, searching ? SW_SHOW : SW_HIDE);
	ShowWindow(self->search_list, searching ? SW_SHOW : SW_HIDE);
}

static void pick_tab(help_window *self, int tab)
{
	int index;
	const int count = TabCtrl_GetItemCount(self->tabs);
	for (index = 0; index < count; ++index) {
		TCITEMW about = {TCIF_PARAM};
		SendMessageW(self->tabs, TCM_GETITEMW, index, (LPARAM)&about);
		if (about.lParam == tab) {
			TabCtrl_SetCurSel(self->tabs, index);
			self->tab = tab;
			place_tab(self);
		}
	}
}

static void place_parts(help_window *self)
{
	RECT box, bar = {0};
	int left = 0;
	GetClientRect(self->handle, &box);
	if (self->bar) {
		SendMessageW(self->bar, TB_AUTOSIZE, 0, 0);
		GetWindowRect(self->bar, &bar);
		box.top = bar.bottom - bar.top;
	}
	if (self->expanded && self->navigation) {
		self->navigation_width = max(60, min(self->navigation_width, max(box.right - 60, 60)));
		MoveWindow(self->navigation, 0, box.top, self->navigation_width, max(box.bottom - box.top, 0), TRUE);
		left = self->navigation_width + GAP;
	}
	if (self->navigation)
		ShowWindow(self->navigation, self->expanded ? SW_SHOW : SW_HIDE);
	MoveWindow(self->page, left, box.top, max(box.right - left, 0), max(box.bottom - box.top, 0), TRUE);
	self->type->wide.fNotExpanded = self->type->plain.fNotExpanded = !self->expanded;
}

/* ---- the buttons ---- */

static const struct {
	int id;
	DWORD flag;
	const WCHAR *text;
	int action;
} buttons[] = {{IDTB_EXPAND, HHWIN_BUTTON_EXPAND, L"Show", HHACT_EXPAND}, {IDTB_CONTRACT, HHWIN_BUTTON_EXPAND, L"Hide", HHACT_CONTRACT},
	{IDTB_BACK, HHWIN_BUTTON_BACK, L"Back", HHACT_BACK}, {IDTB_FORWARD, HHWIN_BUTTON_FORWARD, L"Forward", HHACT_FORWARD},
	{IDTB_STOP, HHWIN_BUTTON_STOP, L"Stop", HHACT_STOP}, {IDTB_REFRESH, HHWIN_BUTTON_REFRESH, L"Refresh", HHACT_REFRESH},
	{IDTB_HOME, HHWIN_BUTTON_HOME, L"Home", HHACT_HOME}, {IDTB_SYNC, HHWIN_BUTTON_SYNC, L"Locate", HHACT_SYNC},
	{IDTB_TOC_PREV, HHWIN_BUTTON_TOC_PREV, L"Previous", HHACT_TOC_PREV}, {IDTB_TOC_NEXT, HHWIN_BUTTON_TOC_NEXT, L"Next", HHACT_TOC_NEXT},
	{IDTB_PRINT, HHWIN_BUTTON_PRINT, L"Print", HHACT_PRINT}, {IDTB_JUMP1, HHWIN_BUTTON_JUMP1, NULL, HHACT_JUMP1},
	{IDTB_JUMP2, HHWIN_BUTTON_JUMP2, NULL, HHACT_JUMP2}};

static void update_buttons(help_window *self)
{
	if (!self->bar)
		return;
	SendMessageW(self->bar, TB_HIDEBUTTON, IDTB_EXPAND, self->expanded || !self->navigation);
	SendMessageW(self->bar, TB_HIDEBUTTON, IDTB_CONTRACT, !self->expanded || !self->navigation);
	SendMessageW(self->bar, TB_AUTOSIZE, 0, 0);
}

static void create_bar(help_window *self)
{
	const HH_WINTYPE *const type = &self->type->wide;
	const DWORD flags = type->fsValidMembers & HHWIN_PARAM_TB_FLAGS ? type->fsToolBarFlags : HHWIN_DEF_BUTTONS | HHWIN_BUTTON_FORWARD | HHWIN_BUTTON_HOME;
	int index;
	if (type->fsWinProperties & HHWIN_PROP_NO_TOOLBAR || !flags)
		return;
	self->bar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_LIST | CCS_TOP, 0, 0, 0, 0, self->handle, NULL, module, NULL);
	if (!self->bar)
		return;
	SendMessageW(self->bar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	SendMessageW(self->bar, WM_SETFONT, (WPARAM)self->font, FALSE);
	for (index = 0; index < ARRAYSIZE(buttons); ++index) {
		const WCHAR *const text = buttons[index].id == IDTB_JUMP1 ? type->pszJump1 : buttons[index].id == IDTB_JUMP2 ? type->pszJump2 : buttons[index].text;
		TBBUTTON made = {I_IMAGENONE, buttons[index].id, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE | BTNS_SHOWTEXT};
		if (!(flags & buttons[index].flag) || !text)
			continue;
		made.iString = (INT_PTR)text;
		SendMessageW(self->bar, TB_ADDBUTTONSW, 1, (LPARAM)&made);
	}
	self->type->wide.hwndToolBar = self->type->plain.hwndToolBar = self->bar;
}

/* The next or the last page in the order of the contents. */
static void step_contents(help_window *self, int by)
{
	const HTREEITEM item = TreeView_GetSelection(self->tree);
	TVITEMW about = {TVIF_PARAM | TVIF_HANDLE, item};
	LPARAM index;
	if (!item || !TreeView_GetItem(self->tree, &about))
		return;
	for (index = about.lParam + by; index >= 0 && index < self->contents.count; index += by)
		if (self->contents.entries[index].pages) {
			go(self, self->contents.entries[index].pages);
			return;
		}
}

static void press(help_window *self, int id)
{
	const HH_WINTYPE *const type = &self->type->wide;
	const WCHAR *const home = type->pszHome ? type->pszHome : self->book ? self->book->home : NULL;
	BSTR address = NULL;
	int index;
	for (index = 0; index < ARRAYSIZE(buttons); ++index)
		if (buttons[index].id == id && type->fsWinProperties & HHWIN_PROP_TRACKING) {
			IWebBrowser2_get_LocationURL(self->browser, &address);
			if (tell(self, HHN_TRACK, address, buttons[index].action)) {
				SysFreeString(address);
				return;
			}
			SysFreeString(address);
		}
	switch (id) {
	case IDTB_EXPAND:
	case IDTB_CONTRACT:
		self->expanded = id == IDTB_EXPAND;
		update_buttons(self);
		place_parts(self);
		break;
	case IDTB_BACK: IWebBrowser2_GoBack(self->browser); break;
	case IDTB_FORWARD: IWebBrowser2_GoForward(self->browser); break;
	case IDTB_STOP: IWebBrowser2_Stop(self->browser); break;
	case IDTB_REFRESH: IWebBrowser2_Refresh(self->browser); break;
	case IDTB_PRINT: IWebBrowser2_ExecWB(self->browser, OLECMDID_PRINT, OLECMDEXECOPT_PROMPTUSER, NULL, NULL); break;
	case IDTB_TOC_NEXT: step_contents(self, 1); break;
	case IDTB_TOC_PREV: step_contents(self, -1); break;
	case IDTB_HOME:
		if (home)
			go(self, home);
		break;
	case IDTB_SYNC:
		if (SUCCEEDED(IWebBrowser2_get_LocationURL(self->browser, &address)) && address) {
			self->expanded = TRUE;
			update_buttons(self);
			place_parts(self);
			pick_tab(self, TAB_CONTENTS);
			sync_contents(self, address);
		}
		SysFreeString(address);
		break;
	case IDTB_JUMP1:
	case IDTB_JUMP2:
		if (id == IDTB_JUMP1 ? type->pszUrlJump1 != NULL : type->pszUrlJump2 != NULL)
			go(self, id == IDTB_JUMP1 ? type->pszUrlJump1 : type->pszUrlJump2);
		break;
	case ID_INDEX_SHOW: show_entry(self, &self->index, SendMessageW(self->index_list, LB_GETCURSEL, 0, 0)); break;
	case ID_SEARCH_GO: search(self); break;
	}
}

/* ---- the windows ---- */

static void destroyed(help_window *self)
{
	help_window **at;
	HH_WINTYPE *const both[] = {&self->type->wide, &self->type->plain};
	const BOOL quits = (self->type->wide.fsWinProperties & HHWIN_PROP_POST_QUIT) != 0;
	int index;
	for (at = &windows; *at && *at != self; at = &(*at)->next)
		;
	if (*at)
		*at = self->next;
	for (index = 0; index < 2; ++index) {
		GetWindowRect(self->handle, &both[index]->rcWindowPos);
		both[index]->hwndHelp = both[index]->hwndToolBar = both[index]->hwndNavigation = both[index]->hwndHTML = NULL;
	}
	if (self->browser)
		close_browser(self->browser);
	RemovePropW(self->handle, PROPERTY);
	if (self->navigation)
		RemovePropW(self->navigation, PROPERTY);
	RemovePropW(self->page, PROPERTY);
	clear_list(&self->contents);
	clear_list(&self->index);
	clear_list(&self->found);
	close_book(self->book);
	DeleteObject(self->font);
	release_memory(self);
	if (quits)
		PostQuitMessage(0);
}

static LRESULT notified(help_window *self, const NMHDR *about)
{
	if (about->idFrom == ID_TABS && about->code == TCN_SELCHANGE) {
		TCITEMW picked = {TCIF_PARAM};
		SendMessageW(self->tabs, TCM_GETITEMW, TabCtrl_GetCurSel(self->tabs), (LPARAM)&picked);
		self->tab = (int)picked.lParam;
		place_tab(self);
	} else if (about->idFrom == ID_TREE && about->code == TVN_SELCHANGEDW && !self->quiet) {
		show_entry(self, &self->contents, ((const NMTREEVIEWW *)about)->itemNew.lParam);
	}
	return 0;
}

static LRESULT CALLBACK help_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	help_window *const self = of(handle);
	RECT box;
	if (!self)
		return DefWindowProcW(handle, message, word, value);
	switch (message) {
	case WM_SIZE:
		if (handle == self->page && self->browser) {
			GetClientRect(handle, &box);
			move_browser(self->browser, &box);
		} else if (handle == self->navigation) {
			place_tab(self);
		} else if (handle == self->handle && word != SIZE_MINIMIZED && self->page) {
			place_parts(self);
		}
		return 0;
	case WM_COMMAND:
		if (LOWORD(word) == ID_INDEX_WORD && HIWORD(word) == EN_CHANGE)
			follow_word(self);
		else if (LOWORD(word) == ID_INDEX_LIST && HIWORD(word) == LBN_DBLCLK)
			press(self, ID_INDEX_SHOW);
		else if (LOWORD(word) == ID_SEARCH_LIST && HIWORD(word) == LBN_DBLCLK)
			show_entry(self, &self->found, SendMessageW(self->search_list, LB_GETCURSEL, 0, 0));
		else if (HIWORD(word) == BN_CLICKED)
			press(self, LOWORD(word));
		return 0;
	case WM_NOTIFY: return notified(self, (const NMHDR *)value);
	/* What lies between the lists and the page moves the edge of both. */
	case WM_SETCURSOR:
		if (handle == self->handle && LOWORD(value) == HTCLIENT && self->expanded) {
			SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_SIZEWE));
			return TRUE;
		}
		break;
	case WM_LBUTTONDOWN:
		if (handle == self->handle && self->expanded)
			SetCapture(handle);
		return 0;
	case WM_MOUSEMOVE:
		if (handle == self->handle && GetCapture() == handle) {
			self->navigation_width = (short)LOWORD(value) - GAP / 2;
			place_parts(self);
		}
		return 0;
	case WM_LBUTTONUP:
		if (GetCapture() == handle)
			ReleaseCapture();
		return 0;
	case WM_SETFOCUS:
		if (handle == self->handle)
			SetFocus(self->page);
		else if (handle == self->page && GetWindow(handle, GW_CHILD))
			SetFocus(GetWindow(handle, GW_CHILD));
		return 0;
	case WM_GETMINMAXINFO:
		((MINMAXINFO *)value)->ptMinTrackSize.x = max(200, self->type->wide.rcMinSize.right);
		((MINMAXINFO *)value)->ptMinTrackSize.y = max(150, self->type->wide.rcMinSize.bottom);
		return 0;
	case WM_DESTROY:
		if (handle == self->handle)
			destroyed(self);
		return 0;
	}
	return DefWindowProcW(handle, message, word, value);
}

static void register_classes(void)
{
	static BOOL done;
	WNDCLASSW kind = {0, help_proc, 0, 0, module, LoadIconW(NULL, (LPCWSTR)IDI_QUESTION), LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1), NULL, PARENT_CLASS};
	INITCOMMONCONTROLSEX controls = {sizeof controls, ICC_TREEVIEW_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES};
	if (done)
		return;
	done = TRUE;
	InitCommonControlsEx(&controls);
	RegisterClassW(&kind);
	kind.lpszClassName = CHILD_CLASS;
	RegisterClassW(&kind);
}

static HWND part(help_window *self, const WCHAR *kind, const WCHAR *text, DWORD style, DWORD edge, int id)
{
	const HWND made = CreateWindowExW(edge, kind, text, WS_CHILD | WS_TABSTOP | style, 0, 0, 0, 0, self->navigation, (HMENU)(INT_PTR)id, module, NULL);
	SendMessageW(made, WM_SETFONT, (WPARAM)self->font, FALSE);
	return made;
}

static void add_tab(help_window *self, const WCHAR *text, int tab)
{
	TCITEMW made = {TCIF_TEXT | TCIF_PARAM};
	made.pszText = (WCHAR *)text;
	made.lParam = tab;
	SendMessageW(self->tabs, TCM_INSERTITEMW, TabCtrl_GetItemCount(self->tabs), (LPARAM)&made);
}

static void create_navigation(help_window *self)
{
	self->navigation = CreateWindowExW(0, CHILD_CLASS, NULL, WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, self->handle, NULL, module, NULL);
	SetPropW(self->navigation, PROPERTY, self);
	self->tabs = part(self, WC_TABCONTROLW, NULL, WS_VISIBLE | WS_CLIPSIBLINGS, 0, ID_TABS);
	self->tree = part(self, WC_TREEVIEWW, NULL, TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS, WS_EX_CLIENTEDGE, ID_TREE);
	self->index_word = part(self, L"Edit", NULL, ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_INDEX_WORD);
	self->index_list = part(self, L"ListBox", NULL, WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, WS_EX_CLIENTEDGE, ID_INDEX_LIST);
	self->index_show = part(self, L"Button", L"&Display", BS_PUSHBUTTON, 0, ID_INDEX_SHOW);
	self->search_word = part(self, L"Edit", NULL, ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_SEARCH_WORD);
	self->search_go = part(self, L"Button", L"&List Topics", BS_PUSHBUTTON, 0, ID_SEARCH_GO);
	self->search_list = part(self, L"ListBox", NULL, WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, WS_EX_CLIENTEDGE, ID_SEARCH_LIST);
	self->type->wide.hwndNavigation = self->type->plain.hwndNavigation = self->navigation;
}

/* The window takes another book, with its lists. */
static void take_book(help_window *self, book *one)
{
	const HH_WINTYPE *const type = &self->type->wide;
	const WCHAR *const title = type->pszCaption && *type->pszCaption ? type->pszCaption : one->title ? one->title : L"HTML Help";
	const BOOL same = self->book && !lstrcmpiW(self->book->path, one->path);
	const int before = self->tab;
	WCHAR *contents = NULL, *index = NULL, *file, *window;
	if (same) {
		close_book(one);
		return;
	}
	close_book(self->book);
	self->book = one;
	SetWindowTextW(self->handle, title);
	clear_list(&self->contents);
	clear_list(&self->index);
	clear_list(&self->found);
	split_name(type->pszToc, &file, &contents, &window);
	release_memory(window);
	read_list(one, contents ? contents : file ? file : one->contents, &self->contents);
	release_memory(file);
	split_name(type->pszIndex, &file, &index, &window);
	release_memory(window);
	read_list(one, index ? index : file ? file : one->index, &self->index);
	release_memory(file);
	release_memory(contents);
	release_memory(index);
	if (!self->navigation)
		return;
	SendMessageW(self->tabs, TCM_DELETEALLITEMS, 0, 0);
	if (self->contents.count)
		add_tab(self, L"Contents", TAB_CONTENTS);
	if (self->index.count)
		add_tab(self, L"Index", TAB_INDEX);
	add_tab(self, L"Search", TAB_SEARCH);
	self->quiet = TRUE;
	fill_tree(self);
	self->quiet = FALSE;
	fill_list(self->index_list, &self->index, TRUE);
	fill_list(self->search_list, &self->found, FALSE);
	self->tab = self->contents.count ? TAB_CONTENTS : self->index.count ? TAB_INDEX : TAB_SEARCH;
	pick_tab(self, before == TAB_INDEX && self->index.count ? TAB_INDEX : self->tab);
}

static help_window *create_window(HWND caller, window_type *type, const book *one)
{
	HH_WINTYPE *const about = &type->wide;
	const DWORD valid = about->fsValidMembers, properties = about->fsWinProperties;
	const RECT *const box = &about->rcWindowPos;
	const BOOL placed = valid & HHWIN_PARAM_RECT && box->right > box->left && box->bottom > box->top;
	DWORD style = properties & HHWIN_PROP_NODEF_STYLES ? 0 : WS_OVERLAPPEDWINDOW, edge = properties & HHWIN_PROP_NODEF_EXSTYLES ? 0 : WS_EX_APPWINDOW;
	help_window *const self = allocate(sizeof *self);
	NONCLIENTMETRICSW metrics = {sizeof metrics};
	if (!self)
		return NULL;
	register_classes();
	if (valid & HHWIN_PARAM_STYLES)
		style |= about->dwStyles;
	if (valid & HHWIN_PARAM_EXSTYLES)
		edge |= about->dwExStyles;
	if (properties & HHWIN_PROP_ONTOP)
		edge |= WS_EX_TOPMOST;
	if (properties & HHWIN_PROP_NOTITLEBAR)
		style &= ~(DWORD)WS_CAPTION;
	SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0);
	self->font = CreateFontIndirectW(&metrics.lfMessageFont);
	self->type = type;
	self->navigation_width = valid & HHWIN_PARAM_NAV_WIDTH && about->iNavWidth > 0 ? about->iNavWidth : 250;
	self->handle = CreateWindowExW(edge, PARENT_CLASS, L"HTML Help", (style & ~(DWORD)WS_VISIBLE) | WS_CLIPCHILDREN, placed ? box->left : CW_USEDEFAULT,
		placed ? box->top : CW_USEDEFAULT, placed ? box->right - box->left : 800, placed ? box->bottom - box->top : 600, style & WS_CHILD ? caller : NULL, NULL, module, NULL);
	if (!self->handle) {
		DeleteObject(self->font);
		release_memory(self);
		return NULL;
	}
	SetPropW(self->handle, PROPERTY, self);
	self->next = windows;
	windows = self;
	about->hwndHelp = type->plain.hwndHelp = self->handle;
	if (caller)
		about->hwndCaller = type->plain.hwndCaller = caller;
	create_bar(self);
	/* Without a word on it a book with contents gets three panes. */
	if (valid & HHWIN_PARAM_PROPERTIES ? properties & HHWIN_PROP_TRI_PANE : one->contents || one->index) {
		self->expanded = !(valid & HHWIN_PARAM_EXPANSION) || !about->fNotExpanded;
		create_navigation(self);
	}
	self->page = CreateWindowExW(WS_EX_CLIENTEDGE, CHILD_CLASS, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0, 0, self->handle, NULL, module, NULL);
	SetPropW(self->page, PROPERTY, self);
	about->hwndHTML = type->plain.hwndHTML = self->page;
	self->browser = create_browser(self, self->page);
	update_buttons(self);
	place_parts(self);
	tell(self, HHN_WINDOW_CREATE, NULL, 0);
	return self;
}

static help_window *prepare(HWND caller, book *one, const WCHAR *window)
{
	const WCHAR *const name = window && *window ? window : one->window ? one->window : L"$global_help";
	window_type *type;
	help_window *self;
	load_types(one);
	if (!(type = find_type(name))) {
		HH_WINTYPE made = {sizeof made, TRUE, name};
		type = store_type(&made, FALSE);
	}
	if (!type) {
		close_book(one);
		return NULL;
	}
	if (!(self = find_window(type->wide.pszType)) && !(self = create_window(caller, type, one))) {
		close_book(one);
		return NULL;
	}
	take_book(self, one);
	return self;
}

static void present(help_window *self)
{
	const HH_WINTYPE *const type = &self->type->wide;
	int show = type->fsValidMembers & HHWIN_PARAM_SHOWSTATE && type->nShowState ? type->nShowState : SW_SHOW;
	if (IsIconic(self->handle))
		show = SW_RESTORE;
	else if (IsWindowVisible(self->handle))
		show = SW_SHOW;
	ShowWindow(self->handle, show);
	SetForegroundWindow(self->handle);
}

HWND show_topic(HWND caller, book *one, const WCHAR *topic, const WCHAR *window)
{
	help_window *const self = prepare(caller, one, window);
	if (!self)
		return NULL;
	if (!topic || !*topic)
		topic = self->type->wide.pszFile && *self->type->wide.pszFile ? self->type->wide.pszFile : self->book->home;
	if (topic)
		go(self, topic);
	present(self);
	return self->handle;
}

HWND show_tab(HWND caller, book *one, const WCHAR *window, int tab, const WCHAR *words)
{
	help_window *const self = prepare(caller, one, window);
	BSTR address = NULL;
	if (!self)
		return NULL;
	self->expanded = self->navigation != NULL;
	update_buttons(self);
	place_parts(self);
	if (self->navigation) {
		pick_tab(self, tab);
		if (words && *words && self->tab == tab && tab != TAB_CONTENTS) {
			SetWindowTextW(tab == TAB_INDEX ? self->index_word : self->search_word, words);
			if (tab == TAB_SEARCH)
				search(self);
		}
	}
	if (self->browser && (FAILED(IWebBrowser2_get_LocationURL(self->browser, &address)) || !address || !*address) && self->book->home)
		go(self, self->book->home);
	SysFreeString(address);
	present(self);
	return self->handle;
}

void close_windows(void)
{
	while (windows) {
		help_window *const first = windows;
		DestroyWindow(first->handle);
		if (windows == first)
			break;
	}
}

BOOL window_key(MSG *message)
{
	help_window *self;
	IOleInPlaceActiveObject *active;
	BOOL taken = FALSE;
	if (message->message < WM_KEYFIRST || message->message > WM_KEYLAST)
		return FALSE;
	for (self = windows; self; self = self->next) {
		if (message->hwnd != self->handle && !IsChild(self->handle, message->hwnd))
			continue;
		if (self->navigation && IsChild(self->navigation, message->hwnd)) {
			if (message->message == WM_KEYDOWN && message->wParam == VK_RETURN) {
				press(self, self->tab == TAB_SEARCH && message->hwnd == self->search_word ? ID_SEARCH_GO : ID_INDEX_SHOW);
				return TRUE;
			}
			return IsDialogMessageW(self->navigation, message);
		}
		if (message->message == WM_KEYDOWN && message->wParam == VK_ESCAPE) {
			PostMessageW(self->handle, WM_CLOSE, 0, 0);
			return TRUE;
		}
		if (self->browser && SUCCEEDED(IWebBrowser2_QueryInterface(self->browser, &IID_IOleInPlaceActiveObject, (void **)&active))) {
			taken = IOleInPlaceActiveObject_TranslateAccelerator(active, message) == S_OK;
			IOleInPlaceActiveObject_Release(active);
		}
		return taken;
	}
	return FALSE;
}
