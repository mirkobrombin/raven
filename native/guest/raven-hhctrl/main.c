/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: HtmlHelp and its commands, and what the library exports. The windows of help live in a thread of their own, so that a
 * program busy with a dialog of its own still has help, unless the program asks to run them itself. */
#include "hhctrl.h"

HINSTANCE module;
LONG objects;

typedef struct {
	HWND caller;
	const WCHAR *file;
	UINT command;
	DWORD_PTR data;
	BOOL plain;
	HWND result;
} request;

#define RUN_REQUEST (WM_APP + 1)

static DWORD thread;
static HWND desk;
static BOOL own_loop;
static HRESULT last_error;

/* ---- memory and text ---- */

void *allocate(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void *resize(void *memory, SIZE_T size) { return memory ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, memory, size) : allocate(size); }

void release_memory(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

WCHAR *copy_part(const WCHAR *text, int length)
{
	WCHAR *const made = allocate((length + 1) * sizeof *made);
	if (made)
		CopyMemory(made, text, length * sizeof *made);
	return made;
}

WCHAR *copy_text(const WCHAR *text) { return text ? copy_part(text, lstrlenW(text)) : NULL; }

WCHAR *widen(const char *text, int length, UINT code_page)
{
	const int own = !text ? 0 : length < 0 ? lstrlenA(text) : length;
	const int size = own ? MultiByteToWideChar(code_page, 0, text, own, NULL, 0) : 0;
	WCHAR *const made = text ? allocate((size + 1) * sizeof *made) : NULL;
	if (made && size)
		MultiByteToWideChar(code_page, 0, text, own, made, size);
	return made;
}

char *narrow(const WCHAR *text)
{
	const int size = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	char *const made = allocate(size + 1);
	if (made)
		WideCharToMultiByte(CP_ACP, 0, text, -1, made, size, NULL, NULL);
	return made;
}

/* ---- the commands ---- */

/* The text a program gives, in its own kind; a small number is no text. */
static WCHAR *given_text(const request *asked, const void *text)
{
	if ((DWORD_PTR)text < 0x10000)
		return NULL;
	return asked->plain ? widen(text, -1, CP_ACP) : copy_text(text);
}

static WCHAR *join_topics(const listing *from, BOOL titles)
{
	SIZE_T size = 1;
	WCHAR *made, *at;
	int index;
	for (index = 0; index < from->count; ++index)
		size += lstrlenW(titles ? from->entries[index].name : from->entries[index].pages) + 1;
	if (!(at = made = allocate(size * sizeof *made)))
		return NULL;
	for (index = 0; index < from->count; ++index) {
		lstrcpyW(at, titles ? from->entries[index].name : from->entries[index].pages);
		at += lstrlenW(at) + 1;
	}
	return made;
}

HWND look_up(HWND caller, book *one, const WCHAR *kind, const HH_AKLINK *link)
{
	listing found = {0}, index = {0};
	WCHAR *pages = NULL, *titles = NULL;
	const WCHAR *chosen;
	HWND shown = NULL;
	int count = 0;
	if (!one)
		return NULL;
	if (kind) {
		find_links(one, kind, link->pszKeywords ? link->pszKeywords : L"", &found);
		count = found.count;
		if (count) {
			pages = join_topics(&found, FALSE);
			titles = join_topics(&found, TRUE);
		}
	} else if (read_list(one, one->index, &index)) {
		const WCHAR *word = link->pszKeywords ? link->pszKeywords : L"";
		while (*word && !count) {
			const int size = StrCSpnW(word, L";");
			int at;
			for (at = 0; at < index.count && !count; ++at)
				if (index.entries[at].pages && lstrlenW(index.entries[at].name) == size && !StrCmpNIW(index.entries[at].name, word, size)) {
					const entry *const own = &index.entries[at];
					const WCHAR *end = own->pages;
					for (; *end; end += lstrlenW(end) + 1)
						++count;
					pages = copy_part(own->pages, end - own->pages + 1);
					for (end = own->titles; end && *end; end += lstrlenW(end) + 1)
						;
					titles = own->titles ? copy_part(own->titles, end - own->titles + 1) : NULL;
				}
			word += size + (word[size] == ';');
		}
	}
	if (count && pages) {
		chosen = count > 1 && titles ? choose_page(caller, pages, titles) : pages;
		if (chosen)
			shown = show_topic(caller, one, chosen, link->pszWindow);
		else
			close_book(one);
	} else if (link->pszUrl && *link->pszUrl) {
		shown = show_topic(caller, one, link->pszUrl, link->pszWindow);
	} else if (link->pszMsgText && *link->pszMsgText) {
		MessageBoxW(caller, link->pszMsgText, link->pszMsgTitle ? link->pszMsgTitle : L"HTML Help", MB_OK | MB_ICONINFORMATION);
		close_book(one);
	} else if (link->fIndexOnFail) {
		shown = show_tab(caller, one, link->pszWindow, TAB_INDEX, link->pszKeywords);
	} else {
		close_book(one);
	}
	clear_list(&found);
	clear_list(&index);
	release_memory(pages);
	release_memory(titles);
	return shown;
}

static HWND run_lookup(const request *asked, book *one, const WCHAR *window)
{
	const HH_AKLINK *const given = (const HH_AKLINK *)asked->data;
	HH_AKLINK own;
	HWND shown;
	if (!given || given->cbStruct < (int)sizeof own) {
		close_book(one);
		return NULL;
	}
	own = *given;
	own.pszKeywords = given_text(asked, given->pszKeywords);
	own.pszUrl = given_text(asked, given->pszUrl);
	own.pszMsgText = given_text(asked, given->pszMsgText);
	own.pszMsgTitle = given_text(asked, given->pszMsgTitle);
	own.pszWindow = given->pszWindow ? given_text(asked, given->pszWindow) : copy_text(window);
	shown = look_up(asked->caller, one, asked->command == HH_ALINK_LOOKUP ? L"ALink Name" : NULL, &own);
	release_memory((void *)own.pszKeywords);
	release_memory((void *)own.pszUrl);
	release_memory((void *)own.pszMsgText);
	release_memory((void *)own.pszMsgTitle);
	release_memory((void *)own.pszWindow);
	return shown;
}

/* A line of help beside the pointer or a control: the program's own text, one of its resources or a line of the book. */
static HWND run_popup(const request *asked, const book *one, const WCHAR *topic)
{
	HH_POPUP about = {sizeof about};
	WCHAR *text = NULL, *font = NULL;
	HWND shown = NULL;
	if (asked->command == HH_DISPLAY_TEXT_POPUP) {
		const HH_POPUP *const given = (const HH_POPUP *)asked->data;
		if (!given)
			return NULL;
		about = *given;
		font = given_text(asked, given->pszFont);
		if (given->idString && one) {
			text = popup_text(one, topic, given->idString);
		} else if (given->idString) {
			WCHAR line[1024];
			if (LoadStringW(given->hinst, given->idString, line, ARRAYSIZE(line)))
				text = copy_text(line);
		} else {
			text = given_text(asked, given->pszText);
		}
	} else {
		/* Pairs of a control's number and its text's, with a zero after the last. The text is that of the control under the pointer, or of the
		 * one that has the keys when the help was asked for by a key. */
		const DWORD *pair = (const DWORD *)asked->data;
		HWND at = asked->caller;
		RECT box;
		int id = GetDlgCtrlID(at);
		if (asked->command == HH_TP_HELP_CONTEXTMENU && (GetWindowLongW(at, GWL_STYLE) & WS_CHILD) == 0) {
			POINT place;
			GetCursorPos(&place);
			ScreenToClient(at, &place);
			at = ChildWindowFromPointEx(at, place, CWP_SKIPINVISIBLE);
			id = at ? GetDlgCtrlID(at) : 0;
		}
		while (pair && pair[0] && (int)pair[0] != id)
			pair += 2;
		if (!pair || !pair[0] || pair[1] == (DWORD)-1 || !one)
			return NULL;
		text = popup_text(one, topic, pair[1]);
		GetWindowRect(at, &box);
		about.pt.x = (box.left + box.right) / 2;
		about.pt.y = box.bottom;
		about.clrForeground = about.clrBackground = (COLORREF)-1;
		SetRect(&about.rcMargins, -1, -1, -1, -1);
	}
	about.pszFont = font;
	if (text)
		shown = show_popup(asked->caller, &about, text);
	release_memory(text);
	release_memory(font);
	return shown;
}

static HWND run_type(const request *asked, const book *one, const WCHAR *window)
{
	const window_type *type;
	WCHAR *name;
	if (asked->command == HH_SET_WIN_TYPE)
		return asked->data && store_type((const HH_WINTYPE *)asked->data, asked->plain) ? (HWND)(LONG_PTR)1 : NULL;
	if (one)
		load_types(one);
	/* The name comes with the book, or by itself in its place. */
	name = window ? copy_text(window) : copy_text(one && one->window ? one->window : L"");
	type = name ? find_type(name) : NULL;
	release_memory(name);
	if (!type)
		return (HWND)(LONG_PTR)-1;
	if (asked->command == HH_GET_WIN_HANDLE)
		return type->wide.hwndHelp;
	if (asked->data)
		*(const HH_WINTYPE **)asked->data = asked->plain ? &type->plain : &type->wide;
	return type->wide.hwndHelp;
}

static HWND run_commands(const request *asked)
{
	WCHAR *file, *topic, *window, *extra;
	book *one;
	HWND result = NULL;
	switch (asked->command) {
	case HH_CLOSE_ALL:
		close_windows();
		return NULL;
	case HH_GET_LAST_ERROR:
		return NULL;
	case HH_SET_GLOBAL_PROPERTY: case HH_SET_INFO_TYPE: case HH_RESET_IT_FILTER: case HH_SET_INCLUSIVE_FILTER: case HH_SET_EXCLUSIVE_FILTER:
	case HH_ENUM_INFO_TYPE: case HH_ENUM_CATEGORY: case HH_ENUM_CATEGORY_IT: case HH_SET_QUERYSERVICE:
		return NULL;
	}
	split_name(asked->file, &file, &topic, &window);
	one = open_book(file);
	last_error = one ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	switch (asked->command) {
	case HH_DISPLAY_TOPIC:
	case HH_SAFE_DISPLAY_TOPIC:
		extra = given_text(asked, (const void *)asked->data);
		if (one) {
			WCHAR *more, *place, *other;
			/* The page may come by itself, with or without the name of the book before it. */
			split_name(extra && StrStrW(extra, L"::") ? extra : NULL, &more, &place, &other);
			result = show_topic(asked->caller, one, place ? place : extra && *extra ? extra : topic, window ? window : other);
			one = NULL;
			release_memory(more);
			release_memory(place);
			release_memory(other);
		} else if (asked->file && *asked->file) {
			WCHAR said[700];
			wnsprintfW(said, ARRAYSIZE(said), L"Cannot open the file: %s.", asked->file);
			MessageBoxW(asked->caller, said, L"HTML Help", MB_OK | MB_ICONERROR);
		}
		release_memory(extra);
		break;
	case HH_DISPLAY_TOC:
	case HH_DISPLAY_INDEX:
		if (one) {
			extra = given_text(asked, (const void *)asked->data);
			if (asked->command == HH_DISPLAY_TOC && (topic || extra))
				result = show_topic(asked->caller, one, topic ? topic : extra, window);
			else
				result = show_tab(asked->caller, one, window, asked->command == HH_DISPLAY_TOC ? TAB_CONTENTS : TAB_INDEX, extra);
			one = NULL;
			release_memory(extra);
		}
		break;
	case HH_DISPLAY_SEARCH:
		if (one) {
			const HH_FTS_QUERY *const query = (const HH_FTS_QUERY *)asked->data;
			extra = query ? given_text(asked, query->pszSearchQuery) : NULL;
			result = show_tab(asked->caller, one, window, TAB_SEARCH, extra);
			one = NULL;
			release_memory(extra);
		}
		break;
	case HH_HELP_CONTEXT:
		if (one) {
			extra = topic_of_number(one, (DWORD)asked->data);
			if (extra) {
				result = show_topic(asked->caller, one, extra, window);
				one = NULL;
			} else {
				last_error = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				MessageBoxW(asked->caller, L"HH_HELP_CONTEXT called without a [MAP] section.", L"HTML Help", MB_OK | MB_ICONERROR);
			}
			release_memory(extra);
		}
		break;
	case HH_KEYWORD_LOOKUP:
	case HH_ALINK_LOOKUP:
		result = run_lookup(asked, one, window);
		one = NULL;
		break;
	case HH_SYNC: {
		help_window *const shown = find_window(window ? window : one && one->window ? one->window : NULL);
		extra = given_text(asked, (const void *)asked->data);
		if (shown && extra) {
			WCHAR *const whole = topic_address(shown->book, extra);
			if (whole && sync_contents(shown, whole))
				result = shown->handle;
			release_memory(whole);
		}
		release_memory(extra);
		break;
	}
	case HH_SET_WIN_TYPE:
	case HH_GET_WIN_TYPE:
	case HH_GET_WIN_HANDLE:
		result = run_type(asked, one, window ? window : one ? NULL : file);
		break;
	case HH_DISPLAY_TEXT_POPUP:
	case HH_TP_HELP_CONTEXTMENU:
	case HH_TP_HELP_WM_HELP:
		result = run_popup(asked, one, topic);
		break;
	}
	close_book(one);
	release_memory(file);
	release_memory(topic);
	release_memory(window);
	return result;
}

/* ---- the thread of the windows ---- */

static LRESULT CALLBACK desk_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	if (message == RUN_REQUEST) {
		request *const asked = (request *)value;
		asked->result = run_commands(asked);
		return 0;
	}
	return DefWindowProcW(handle, message, word, value);
}

static DWORD WINAPI run_windows(void *ready)
{
	WNDCLASSW kind = {0, desk_proc, 0, 0, module, NULL, NULL, NULL, NULL, L"RavenHelpDesk"};
	const HRESULT started = OleInitialize(NULL);
	MSG message;
	RegisterClassW(&kind);
	desk = CreateWindowExW(0, kind.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, module, NULL);
	SetEvent((HANDLE)ready);
	while (desk && GetMessageW(&message, NULL, 0, 0) > 0)
		if (!window_key(&message)) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
	if (SUCCEEDED(started))
		OleUninitialize();
	return 0;
}

static BOOL start_thread(void)
{
	static SRWLOCK lock = SRWLOCK_INIT;
	AcquireSRWLockExclusive(&lock);
	if (!desk) {
		const HANDLE ready = CreateEventW(NULL, TRUE, FALSE, NULL);
		HMODULE kept;
		HANDLE made;
		/* The library stays as long as its thread runs, whatever the program unloads. */
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (const WCHAR *)run_windows, &kept);
		if ((made = CreateThread(NULL, 0, run_windows, ready, 0, &thread))) {
			WaitForSingleObject(ready, INFINITE);
			CloseHandle(made);
		}
		CloseHandle(ready);
	}
	ReleaseSRWLockExclusive(&lock);
	return desk != NULL;
}

static HWND run_help(request *asked)
{
	switch (asked->command) {
	case HH_INITIALIZE:
		own_loop = TRUE;
		if (asked->data)
			*(DWORD *)asked->data = 1;
		return (HWND)(LONG_PTR)1;
	case HH_UNINITIALIZE:
		close_windows();
		own_loop = FALSE;
		return NULL;
	case HH_PRETRANSLATEMESSAGE: return (HWND)(LONG_PTR)(asked->data && window_key((MSG *)asked->data));
	case HH_GET_LAST_ERROR:
		if (asked->data) {
			struct {
				int size;
				HRESULT status;
				BSTR text;
			} *const about = (void *)asked->data;
			about->status = last_error;
			about->text = NULL;
			return (HWND)(LONG_PTR)1;
		}
		return NULL;
	}
	if (own_loop || GetCurrentThreadId() == thread)
		return run_commands(asked);
	/* Nothing to close, and no thread to start for it. */
	if (asked->command == HH_CLOSE_ALL && !desk)
		return NULL;
	if (!start_thread())
		return NULL;
	/* Closing waits for no one: the program may be on its way out with the lock of its libraries held. */
	if (asked->command == HH_CLOSE_ALL) {
		SendMessageTimeoutW(desk, RUN_REQUEST, 0, (LPARAM)asked, SMTO_NORMAL, 5000, NULL);
		return NULL;
	}
	AllowSetForegroundWindow(GetCurrentProcessId());
	SendMessageW(desk, RUN_REQUEST, 0, (LPARAM)asked);
	return asked->result;
}

HWND WINAPI HtmlHelpW(HWND caller, LPCWSTR file, UINT command, DWORD_PTR data)
{
	request asked = {caller, file, command, data, FALSE};
	return run_help(&asked);
}

HWND WINAPI HtmlHelpA(HWND caller, LPCSTR file, UINT command, DWORD_PTR data)
{
	WCHAR *const wide = file ? widen(file, -1, CP_ACP) : NULL;
	request asked = {caller, wide, command, data, TRUE};
	const HWND result = run_help(&asked);
	release_memory(wide);
	return result;
}

/* ---- hh.exe ---- */

static BOOL save_part(IStorage *folder, const WCHAR *name, const WCHAR *path)
{
	IStream *from, *to;
	ULARGE_INTEGER all;
	HRESULT status;
	if (FAILED(IStorage_OpenStream(folder, name, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, 0, &from)))
		return FALSE;
	all.QuadPart = ~(ULONGLONG)0 >> 1;
	if (SUCCEEDED(status = SHCreateStreamOnFileW(path, STGM_CREATE | STGM_WRITE, &to))) {
		status = IStream_CopyTo(from, to, all, NULL, NULL);
		IStream_Release(to);
	}
	IStream_Release(from);
	return SUCCEEDED(status);
}

/* Every file of the book under the folder. Names that would lead out of it are left out. */
static void save_all(IStorage *folder, const WCHAR *path)
{
	IEnumSTATSTG *names;
	STATSTG about;
	CreateDirectoryW(path, NULL);
	if (FAILED(IStorage_EnumElements(folder, 0, NULL, 0, &names)))
		return;
	while (IEnumSTATSTG_Next(names, 1, &about, NULL) == S_OK) {
		WCHAR whole[MAX_PATH];
		IStorage *inner;
		if (!StrPBrkW(about.pwcsName, L"\\/:*?\"<>|") && lstrcmpW(about.pwcsName, L"..") && lstrcmpW(about.pwcsName, L".") && *about.pwcsName != '#' &&
			*about.pwcsName != '$' && PathCombineW(whole, path, about.pwcsName)) {
			if (about.type != STGTY_STORAGE) {
				save_part(folder, about.pwcsName, whole);
			} else if (SUCCEEDED(IStorage_OpenStorage(folder, about.pwcsName, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &inner))) {
				save_all(inner, whole);
				IStorage_Release(inner);
			}
		}
		CoTaskMemFree(about.pwcsName);
	}
	IEnumSTATSTG_Release(names);
}

/* The next word of a command line, which may be in quotes. */
static WCHAR *next_word(const WCHAR **line)
{
	const WCHAR *at = *line + StrSpnW(*line, L" \t");
	const BOOL quoted = *at == '"';
	const int length = StrCSpnW(at + quoted, quoted ? L"\"" : L" \t");
	WCHAR *const made = *at ? copy_part(at + quoted, length) : NULL;
	at += quoted + length;
	*line = at + (quoted && *at == '"');
	return made;
}

/* hh.exe [-mapid N] [-decompile FOLDER] FILE[::/PAGE][>WINDOW] */
int WINAPI doWinMain(HINSTANCE instance, LPSTR line)
{
	WCHAR *const own = widen(line ? line : "", -1, CP_ACP), *word = NULL, *folder = NULL;
	const WCHAR *at = own;
	const HRESULT started = OleInitialize(NULL);
	BOOL numbered = FALSE;
	int number = 0, result = 0;
	MSG message;
	while (at && (word = next_word(&at)) && *word == '-') {
		if (!lstrcmpiW(word, L"-mapid")) {
			WCHAR *const value = next_word(&at);
			numbered = value && StrToIntExW(value, STIF_SUPPORT_HEX, &number);
			release_memory(value);
		} else if (!lstrcmpiW(word, L"-decompile")) {
			folder = next_word(&at);
		}
		release_memory(word);
	}
	own_loop = TRUE;
	if (!at || !word) {
		result = -1;
	} else if (folder) {
		book *const one = open_book(word);
		if (one)
			save_all(one->storage, folder);
		else
			result = -1;
		close_book(one);
	} else {
		/* A name with blanks may come without quotes. */
		WCHAR *whole = NULL;
		SIZE_T size = lstrlenW(word) + lstrlenW(at) + 1;
		if ((whole = allocate(size * sizeof *whole))) {
			lstrcpyW(whole, word);
			lstrcatW(whole, at);
		}
		HtmlHelpW(NULL, whole, numbered ? HH_HELP_CONTEXT : HH_DISPLAY_TOPIC, numbered ? number : 0);
		release_memory(whole);
		while (find_window(NULL) && GetMessageW(&message, NULL, 0, 0) > 0)
			if (!window_key(&message)) {
				TranslateMessage(&message);
				DispatchMessageW(&message);
			}
	}
	release_memory(word);
	release_memory(folder);
	release_memory(own);
	if (SUCCEEDED(started))
		OleUninitialize();
	return result;
}

/* ---- the class of the button ---- */

static HRESULT WINAPI factory_QueryInterface(IClassFactory *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory) ? face : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef(IClassFactory *face) { return 2; }
static ULONG WINAPI factory_Release(IClassFactory *face) { return 1; }
static HRESULT WINAPI factory_CreateInstance(IClassFactory *face, IUnknown *outer, REFIID riid, void **out) { return create_button(outer, riid, out); }

static HRESULT WINAPI factory_LockServer(IClassFactory *face, BOOL lock)
{
	if (lock)
		InterlockedIncrement(&objects);
	else
		InterlockedDecrement(&objects);
	return S_OK;
}

static IClassFactoryVtbl factory_methods = {factory_QueryInterface, factory_AddRef, factory_Release, factory_CreateInstance, factory_LockServer};
static IClassFactory factory = {&factory_methods};

static const CLSID button_class = {0xadb880a6, 0xd8ff, 0x11cf, {0x93, 0x77, 0x00, 0xaa, 0x00, 0x3b, 0x7a, 0x11}};
/* The control under its later number, which pages made by newer tools name. */
static const CLSID later_class = {0x52a2aaae, 0x085d, 0x4187, {0x97, 0xea, 0x8c, 0x30, 0xdb, 0x99, 0x04, 0x36}};

HRESULT WINAPI DllGetClassObject(REFCLSID id, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return IsEqualGUID(id, &button_class) || IsEqualGUID(id, &later_class) ? IClassFactory_QueryInterface(&factory, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return objects || desk ? S_FALSE : S_OK; }
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		module = instance;
		DisableThreadLibraryCalls(instance);
	}
	return TRUE;
}
