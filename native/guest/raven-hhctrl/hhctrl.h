/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: compiled help files shown in windows of their own. What a file says of itself is read in book.c, its contents and
 * index in lists.c, its words in search.c; window.c is the window, page.c the browser within it, popup.c the small windows of a line of help and
 * button.c the control pages hold. */
#ifndef RAVEN_HHCTRL_H
#define RAVEN_HHCTRL_H

#ifndef UNICODE
#define UNICODE
#endif
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <olectl.h>
#include <exdisp.h>
#include <exdispid.h>
#include <shlwapi.h>
#include <htmlhelp.h>

extern HINSTANCE module;
extern LONG objects;

void *allocate(SIZE_T size);
void *resize(void *memory, SIZE_T size);
void release_memory(void *memory);
WCHAR *copy_part(const WCHAR *text, int length);
WCHAR *copy_text(const WCHAR *text);
/* The text of a program or a file, with -1 for all of it. */
WCHAR *widen(const char *text, int length, UINT code_page);
char *narrow(const WCHAR *text);

/* ---- book.c: a help file ---- */

typedef struct {
	WCHAR *path;
	IStorage *storage;
	UINT code_page;
	/* As the file has them, each NULL when it says nothing: the contents, the index, the first page, the title and the window. */
	WCHAR *contents, *index, *home, *title, *window;
	char *strings;
	DWORD strings_size;
} book;

/* The help file of a name, looked for where programs and Windows keep theirs, or NULL. */
book *open_book(const WCHAR *name);
void close_book(book *one);
/* A file within the book, with a zero after its end; its name may start with a slash. */
char *read_part(const book *one, const WCHAR *name, DWORD *size);
WCHAR *topic_address(const book *one, const WCHAR *topic);
/* The page the book has for a number, or NULL. */
WCHAR *topic_of_number(const book *one, DWORD number);
/* A name such as "a.chm::/page.htm#place>window" taken apart; each part is NULL when it is not there. */
void split_name(const WCHAR *name, WCHAR **file, WCHAR **topic, WCHAR **window);

/* ---- window types ---- */

enum { TYPE_STRINGS = 11 };

typedef struct window_type window_type;
struct window_type {
	window_type *next;
	/* Once for each kind of program. Programs get these structures to read and write, so the strings are also kept beside them, to be let go. */
	HH_WINTYPE wide, plain;
	void *strings[2][TYPE_STRINGS];
};

window_type *find_type(const WCHAR *name);
window_type *store_type(const HH_WINTYPE *given, BOOL plain);
/* The types a book defines. */
void load_types(const book *one);

/* ---- lists.c: the contents and the index of a book ---- */

typedef struct {
	int depth;
	WCHAR *name;
	/* The pages, one after the other with a zero at the end of each and one more after the last, and their titles. */
	WCHAR *pages, *titles;
} entry;

typedef struct {
	entry *entries;
	int count;
} listing;

BOOL read_list(const book *one, const WCHAR *file, listing *out);
void clear_list(listing *one);

/* ---- search.c ---- */

/* The pages of the book with all the words, or with an object that has the keyword under the given name. */
void find_words(const book *one, const WCHAR *words, BOOL titles_only, listing *out);
void find_links(const book *one, const WCHAR *kind, const WCHAR *keywords, listing *out);

/* ---- page.c: the browser ---- */

typedef struct help_window help_window;

IWebBrowser2 *create_browser(help_window *owner, HWND parent);
void move_browser(IWebBrowser2 *browser, const RECT *box);
void close_browser(IWebBrowser2 *browser);

/* ---- window.c ---- */

enum { TAB_CONTENTS, TAB_INDEX, TAB_SEARCH, TAB_COUNT };

struct help_window {
	help_window *next;
	HWND handle, bar, navigation, tabs, tree, index_word, index_list, index_show, search_word, search_list, search_go, page;
	IWebBrowser2 *browser;
	window_type *type;
	book *book;
	listing contents, index, found;
	BOOL expanded, quiet;
	int navigation_width, tab;
	HFONT font;
};

/* Shows a page of the book in the window of the type, making it when it is not there. The window takes the book over. */
HWND show_topic(HWND caller, book *one, const WCHAR *topic, const WCHAR *window);
HWND show_tab(HWND caller, book *one, const WCHAR *window, int tab, const WCHAR *words);
help_window *find_window(const WCHAR *type);
BOOL sync_contents(help_window *self, const WCHAR *address);
void went_to(help_window *self, const WCHAR *address);
void close_windows(void);
BOOL window_key(MSG *message);
/* The page the user picks among many; NULL when none is wanted. */
const WCHAR *choose_page(HWND owner, const WCHAR *pages, const WCHAR *titles);

/* ---- popup.c ---- */

HWND show_popup(HWND caller, const HH_POPUP *about, const WCHAR *text);
/* The text a book's file of short help has for a number. */
WCHAR *popup_text(const book *one, const WCHAR *file, DWORD number);

/* ---- button.c ---- */

HRESULT create_button(IUnknown *outer, REFIID riid, void **out);

/* ---- main.c ---- */

HWND look_up(HWND caller, book *one, const WCHAR *kind, const HH_AKLINK *link);

#endif
