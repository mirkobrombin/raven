/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the programs that can open a kind of file, as objects a program lists, and the window a user chooses one in. */
#undef _WIN32_WINNT
#undef NTDDI_VERSION
#define _WIN32_WINNT 0x0a00
#define NTDDI_VERSION 0x0a000000
#include "association.h"
#include "classes.h"
#include "commdlg.h"

typedef struct {
	WCHAR program[MAX_PATH], command[2 * MAX_PATH];
	BOOL recommended;
} choice;

typedef struct {
	choice *rows;
	UINT count, room;
} choices;

/* ---- the programs ---- */

/* The program of a command line, with its whole path when it is found. */
static void program_in(const WCHAR *command, WCHAR *out)
{
	WCHAR name[MAX_PATH];
	const WCHAR stop = *command == '"' ? '"' : ' ';
	int length = 0;
	if (stop == '"')
		++command;
	while (command[length] && command[length] != stop && length < MAX_PATH - 1)
		length++;
	lstrcpynW(name, command, length + 1);
	if (!SearchPathW(NULL, name, L".exe", MAX_PATH, out, NULL))
		lstrcpynW(out, name, MAX_PATH);
}

static void add_command(choices *list, const WCHAR *command, BOOL recommended)
{
	choice row = {.recommended = recommended};
	if (!*command)
		return;
	lstrcpynW(row.command, command, ARRAYSIZE(row.command));
	program_in(command, row.program);
	/* One line for each program, however many classes lead to it. */
	for (UINT index = 0; index < list->count; ++index)
		if (!lstrcmpiW(list->rows[index].program, row.program)) {
			list->rows[index].recommended |= recommended;
			return;
		}
	if (list->count == list->room) {
		const UINT room = list->room ? list->room * 2 : 8;
		choice *const rows = list->rows ? HeapReAlloc(GetProcessHeap(), 0, list->rows, room * sizeof *rows) : HeapAlloc(GetProcessHeap(), 0, room * sizeof *rows);
		if (!rows)
			return;
		list->rows = rows;
		list->room = room;
	}
	list->rows[list->count++] = row;
}

static void add_class(choices *list, const WCHAR *prefix, const WCHAR *class, BOOL recommended)
{
	static const WCHAR rest[] = L"\\shell\\open\\command";
	WCHAR key[2 * MAX_PATH], command[2 * MAX_PATH];
	if (!*class || lstrlenW(prefix) + lstrlenW(class) + (int)ARRAYSIZE(rest) > (int)ARRAYSIZE(key))
		return;
	lstrcpyW(key, prefix);
	lstrcatW(key, class);
	lstrcatW(key, rest);
	if (raven_class_value(key, NULL, command, ARRAYSIZE(command)))
		add_command(list, command, recommended);
}

static HKEY kind_key(const WCHAR *extension, const WCHAR *name)
{
	WCHAR path[MAX_PATH + 32];
	HKEY key = NULL;
	if (lstrlenW(extension) >= MAX_PATH)
		return NULL;
	lstrcpyW(path, extension);
	lstrcatW(path, name);
	return RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key) ? NULL : key;
}

static BOOL is_plain_text(const WCHAR *extension)
{
	static const WCHAR *const kinds[] = {L".txt", L".log", L".ini", L".inf"};
	for (int index = 0; index < ARRAYSIZE(kinds); ++index)
		if (!lstrcmpiW(extension, kinds[index]))
			return TRUE;
	return FALSE;
}

/* First what the kind of file names itself, which is what is recommended for it, then every program that says it opens files. */
static void find_programs(choices *list, const WCHAR *extension, BOOL all)
{
	WCHAR name[MAX_PATH], command[2 * MAX_PATH];
	DWORD size;
	HKEY key;
	if (*extension == '.') {
		if (raven_class_value(extension, NULL, name, ARRAYSIZE(name)))
			add_class(list, L"", name, TRUE);
		if ((key = kind_key(extension, L"\\OpenWithProgids"))) {
			for (DWORD index = 0; size = ARRAYSIZE(name), !RegEnumValueW(key, index, name, &size, NULL, NULL, NULL, NULL); ++index)
				add_class(list, L"", name, TRUE);
			RegCloseKey(key);
		}
		if ((key = kind_key(extension, L"\\OpenWithList"))) {
			for (DWORD index = 0; size = ARRAYSIZE(name), !RegEnumKeyExW(key, index, name, &size, NULL, NULL, NULL, NULL); ++index)
				add_class(list, L"Applications\\", name, TRUE);
			RegCloseKey(key);
		}
	}
	/* The system's own editor needs no entry. */
	const BOOL text = is_plain_text(extension);
	if (text || all) {
		GetSystemDirectoryW(command, MAX_PATH);
		lstrcatW(command, L"\\notepad.exe");
		if (GetFileAttributesW(command) != INVALID_FILE_ATTRIBUTES) {
			lstrcatW(command, L" %1");
			add_command(list, command, text);
		}
	}
	if (all && !RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Applications", 0, KEY_READ, &key)) {
		for (DWORD index = 0; size = ARRAYSIZE(name), !RegEnumKeyExW(key, index, name, &size, NULL, NULL, NULL, NULL); ++index)
			if (RegGetValueW(key, name, L"NoOpenWith", RRF_RT_ANY, NULL, NULL, NULL))
				add_class(list, L"Applications\\", name, FALSE);
		RegCloseKey(key);
	}
}

/* ---- opening ---- */

/* The command with the file in the places kept for it, or after it when there are none. */
static BOOL command_for(const WCHAR *command, const WCHAR *file, WCHAR *out, int room)
{
	const int file_length = lstrlenW(file);
	int length = 0;
	BOOL placed = FALSE;
	for (; *command; ++command) {
		if (*command == '%' && command[1] && StrChrW(L"1lLvV", command[1])) {
			const BOOL quoted = length && out[length - 1] == '"';
			if (length + file_length + 3 > room)
				return FALSE;
			if (!quoted)
				out[length++] = '"';
			lstrcpyW(out + length, file);
			length += file_length;
			if (!quoted)
				out[length++] = '"';
			placed = TRUE;
			++command;
		} else if (*command == '%' && command[1] == '*')
			++command;
		else if (length + 1 < room)
			out[length++] = *command;
		else
			return FALSE;
	}
	if (!placed) {
		if (length + file_length + 4 > room)
			return FALSE;
		out[length++] = ' ';
		out[length++] = '"';
		lstrcpyW(out + length, file);
		length += file_length;
		out[length++] = '"';
	}
	out[length] = 0;
	return TRUE;
}

static HRESULT open_with(const choice *with, const WCHAR *file)
{
	enum { ROOM = 32768 };
	STARTUPINFOW startup = {.cb = sizeof startup};
	PROCESS_INFORMATION process;
	WCHAR *const line = HeapAlloc(GetProcessHeap(), 0, ROOM * sizeof(WCHAR));
	HRESULT status = S_OK;
	if (!line)
		return E_OUTOFMEMORY;
	if (!command_for(with->command, file, line, ROOM))
		status = HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
	else if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
		status = HRESULT_FROM_WIN32(GetLastError());
	else {
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
	}
	HeapFree(GetProcessHeap(), 0, line);
	return status;
}

/* The kind opens with the program from now on, for this user. */
static HRESULT make_default(const choice *with, const WCHAR *extension)
{
	WCHAR path[2 * MAX_PATH], class[MAX_PATH + 16] = L"Applications\\";
	lstrcatW(class, file_part(with->program));
	lstrcpyW(path, L"Software\\Classes\\");
	lstrcatW(path, class);
	lstrcatW(path, L"\\shell\\open\\command");
	LONG status = RegSetKeyValueW(HKEY_CURRENT_USER, path, NULL, REG_SZ, with->command, (lstrlenW(with->command) + 1) * sizeof(WCHAR));
	if (!status) {
		lstrcpyW(path, L"Software\\Classes\\");
		lstrcpynW(path + lstrlenW(path), extension, MAX_PATH);
		status = RegSetKeyValueW(HKEY_CURRENT_USER, path, NULL, REG_SZ, class, (lstrlenW(class) + 1) * sizeof(WCHAR));
	}
	if (!status)
		SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
	return HRESULT_FROM_WIN32(status);
}

/* ---- the objects ---- */

typedef struct {
	IAssocHandler face;
	LONG references;
	choice with;
	WCHAR extension[MAX_PATH];
} handler;

static HRESULT WINAPI handler_QueryInterface(IAssocHandler *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IAssocHandler) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IAssocHandler_AddRef(face);
	return S_OK;
}

static ULONG WINAPI handler_AddRef(IAssocHandler *face) { return InterlockedIncrement(&((handler *)face)->references); }

static ULONG WINAPI handler_Release(IAssocHandler *face)
{
	const ULONG left = InterlockedDecrement(&((handler *)face)->references);
	if (!left)
		HeapFree(GetProcessHeap(), 0, face);
	return left;
}

static HRESULT WINAPI handler_GetName(IAssocHandler *face, LPWSTR *name) { return raven_task_text(((handler *)face)->with.program, name); }

static HRESULT WINAPI handler_GetUIName(IAssocHandler *face, LPWSTR *name)
{
	WCHAR shown[MAX_PATH];
	raven_program_name(((handler *)face)->with.program, shown, ARRAYSIZE(shown));
	return raven_task_text(shown, name);
}

static HRESULT WINAPI handler_GetIconLocation(IAssocHandler *face, LPWSTR *path, int *index)
{
	*index = 0;
	return raven_task_text(((handler *)face)->with.program, path);
}

static HRESULT WINAPI handler_IsRecommended(IAssocHandler *face) { return ((handler *)face)->with.recommended ? S_OK : S_FALSE; }

static HRESULT WINAPI handler_MakeDefault(IAssocHandler *face, LPCWSTR description)
{
	const handler *self = (handler *)face;
	return *self->extension == '.' ? make_default(&self->with, self->extension) : E_FAIL;
}

static HRESULT open_items(const choice *with, IDataObject *data)
{
	IShellItemArray *items = NULL;
	DWORD count = 0;
	HRESULT status = data ? SHCreateShellItemArrayFromDataObject(data, &IID_IShellItemArray, (void **)&items) : E_INVALIDARG;
	if (FAILED(status))
		return status;
	IShellItemArray_GetCount(items, &count);
	for (DWORD index = 0; index < count && SUCCEEDED(status); ++index) {
		IShellItem *item = NULL;
		WCHAR path[MAX_PATH];
		if (SUCCEEDED(status = IShellItemArray_GetItemAt(items, index, &item))) {
			if (SUCCEEDED(status = raven_item_path(item, path)))
				status = open_with(with, path);
			IShellItem_Release(item);
		}
	}
	IShellItemArray_Release(items);
	return status;
}

static HRESULT WINAPI handler_Invoke(IAssocHandler *face, IDataObject *data) { return open_items(&((handler *)face)->with, data); }

typedef struct {
	IAssocHandlerInvoker face;
	LONG references;
	IDataObject *data;
	choice with;
} invoker;

static HRESULT WINAPI invoker_QueryInterface(IAssocHandlerInvoker *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IAssocHandlerInvoker) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IAssocHandlerInvoker_AddRef(face);
	return S_OK;
}

static ULONG WINAPI invoker_AddRef(IAssocHandlerInvoker *face) { return InterlockedIncrement(&((invoker *)face)->references); }

static ULONG WINAPI invoker_Release(IAssocHandlerInvoker *face)
{
	invoker *self = (invoker *)face;
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		IDataObject_Release(self->data);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static HRESULT WINAPI invoker_SupportsSelection(IAssocHandlerInvoker *face) { return S_OK; }
static HRESULT WINAPI invoker_Invoke(IAssocHandlerInvoker *face) { return open_items(&((invoker *)face)->with, ((invoker *)face)->data); }

static const IAssocHandlerInvokerVtbl invoker_table = {invoker_QueryInterface, invoker_AddRef, invoker_Release, invoker_SupportsSelection, invoker_Invoke};

static HRESULT WINAPI handler_CreateInvoker(IAssocHandler *face, IDataObject *data, IAssocHandlerInvoker **out)
{
	if (!data || !out)
		return E_INVALIDARG;
	invoker *made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!(*out = (IAssocHandlerInvoker *)made))
		return E_OUTOFMEMORY;
	made->face.lpVtbl = (IAssocHandlerInvokerVtbl *)&invoker_table;
	made->references = 1;
	made->with = ((handler *)face)->with;
	IDataObject_AddRef(made->data = data);
	return S_OK;
}

static const IAssocHandlerVtbl handler_table = {handler_QueryInterface, handler_AddRef, handler_Release, handler_GetName, handler_GetUIName, handler_GetIconLocation,
	handler_IsRecommended, handler_MakeDefault, handler_Invoke, handler_CreateInvoker};

typedef struct {
	IEnumAssocHandlers face;
	LONG references;
	UINT at;
	choices list;
	WCHAR extension[MAX_PATH];
} handlers;

static HRESULT WINAPI handlers_QueryInterface(IEnumAssocHandlers *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IEnumAssocHandlers) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumAssocHandlers_AddRef(face);
	return S_OK;
}

static ULONG WINAPI handlers_AddRef(IEnumAssocHandlers *face) { return InterlockedIncrement(&((handlers *)face)->references); }

static void free_choices(choices *list)
{
	if (list->rows)
		HeapFree(GetProcessHeap(), 0, list->rows);
}

static ULONG WINAPI handlers_Release(IEnumAssocHandlers *face)
{
	handlers *self = (handlers *)face;
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		free_choices(&self->list);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static HRESULT WINAPI handlers_Next(IEnumAssocHandlers *face, ULONG count, IAssocHandler **out, ULONG *fetched)
{
	handlers *self = (handlers *)face;
	ULONG given = 0;
	for (; given < count && self->at < self->list.count; ++given) {
		handler *made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
		if (!made)
			break;
		made->face.lpVtbl = (IAssocHandlerVtbl *)&handler_table;
		made->references = 1;
		made->with = self->list.rows[self->at++];
		lstrcpyW(made->extension, self->extension);
		out[given] = &made->face;
	}
	if (fetched)
		*fetched = given;
	return given == count ? S_OK : S_FALSE;
}

static const IEnumAssocHandlersVtbl handlers_table = {handlers_QueryInterface, handlers_AddRef, handlers_Release, handlers_Next};

static HRESULT make_handlers(REFIID iid, void **out, handlers **made)
{
	*made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof **made);
	if (!*made)
		return E_OUTOFMEMORY;
	(*made)->face.lpVtbl = (IEnumAssocHandlersVtbl *)&handlers_table;
	(*made)->references = 1;
	const HRESULT status = handlers_QueryInterface(&(*made)->face, iid, out);
	handlers_Release(&(*made)->face);
	return status;
}

HRESULT WINAPI SHAssocEnumHandlers(PCWSTR extension, ASSOC_FILTER filter, IEnumAssocHandlers **out)
{
	handlers *made;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const HRESULT status = make_handlers(&IID_IEnumAssocHandlers, (void **)out, &made);
	if (SUCCEEDED(status)) {
		lstrcpynW(made->extension, extension ? extension : L"", ARRAYSIZE(made->extension));
		find_programs(&made->list, made->extension, !(filter & ASSOC_FILTER_RECOMMENDED));
	}
	return status;
}

/* An address has the program its protocol names, if there is one. */
HRESULT WINAPI SHAssocEnumHandlersForProtocolByApplication(PCWSTR protocol, REFIID iid, void **out)
{
	handlers *made;
	if (!protocol || !out)
		return E_INVALIDARG;
	*out = NULL;
	const HRESULT status = make_handlers(iid, out, &made);
	if (SUCCEEDED(status))
		add_class(&made->list, L"", protocol, TRUE);
	return status;
}

/* ---- the window ---- */

enum { ID_LIST = 101, ID_BROWSE, ID_ALWAYS };

typedef struct {
	const OPENASINFO *request;
	const WCHAR *extension;
	choices list;
	choice chosen;
	BOOL always;
} open_as;

static void fill_list(HWND dialog, const choices *list, int selected)
{
	SendDlgItemMessageW(dialog, ID_LIST, LB_RESETCONTENT, 0, 0);
	for (UINT index = 0; index < list->count; ++index) {
		WCHAR shown[MAX_PATH];
		raven_program_name(list->rows[index].program, shown, ARRAYSIZE(shown));
		SendDlgItemMessageW(dialog, ID_LIST, LB_ADDSTRING, 0, (LPARAM)shown);
	}
	SendDlgItemMessageW(dialog, ID_LIST, LB_SETCURSEL, selected, 0);
	EnableWindow(GetDlgItem(dialog, IDOK), list->count != 0);
}

static void browse(HWND dialog, open_as *self)
{
	WCHAR program[MAX_PATH] = L"", command[MAX_PATH + 8];
	if (!GetFileNameFromBrowse(dialog, program, ARRAYSIZE(program), NULL, L"exe", L"Programs\0*.exe\0All files\0*.*\0", L"Open With"))
		return;
	lstrcpyW(command, L"\"");
	lstrcatW(command, program);
	lstrcatW(command, L"\" \"%1\"");
	const UINT before = self->list.count;
	add_command(&self->list, command, FALSE);
	UINT at = before;
	if (self->list.count == before)
		for (at = 0; at < before && lstrcmpiW(self->list.rows[at].program, program); ++at) {}
	fill_list(dialog, &self->list, at);
}

static INT_PTR CALLBACK open_as_proc(HWND dialog, UINT message, WPARAM first, LPARAM second)
{
	open_as *self = (open_as *)GetWindowLongPtrW(dialog, DWLP_USER);
	if (message == WM_INITDIALOG) {
		self = (open_as *)second;
		SetWindowLongPtrW(dialog, DWLP_USER, second);
		fill_list(dialog, &self->list, 0);
		const BOOL lasting = *self->extension && self->request->oaifInFlags & (OAIF_ALLOW_REGISTRATION | OAIF_REGISTER_EXT);
		CheckDlgButton(dialog, ID_ALWAYS, lasting && self->request->oaifInFlags & OAIF_FORCE_REGISTRATION ? BST_CHECKED : BST_UNCHECKED);
		EnableWindow(GetDlgItem(dialog, ID_ALWAYS), lasting && !(self->request->oaifInFlags & OAIF_FORCE_REGISTRATION));
		return TRUE;
	}
	if (message != WM_COMMAND || !self)
		return FALSE;
	const WORD id = LOWORD(first);
	if (id == ID_BROWSE)
		browse(dialog, self);
	else if (id == IDOK || (id == ID_LIST && HIWORD(first) == LBN_DBLCLK)) {
		const LRESULT at = SendDlgItemMessageW(dialog, ID_LIST, LB_GETCURSEL, 0, 0);
		if (at < 0 || at >= self->list.count)
			return TRUE;
		self->chosen = self->list.rows[at];
		self->always = IsDlgButtonChecked(dialog, ID_ALWAYS) == BST_CHECKED;
		EndDialog(dialog, IDOK);
	} else if (id == IDCANCEL)
		EndDialog(dialog, IDCANCEL);
	else
		return FALSE;
	return TRUE;
}

HRESULT WINAPI SHOpenWithDialog(HWND window, const OPENASINFO *request)
{
	if (!request || !request->pcszFile)
		return E_INVALIDARG;
	Template *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	open_as self = {.request = request, .extension = PathFindExtensionW(request->pcszFile)};
	WCHAR text[MAX_PATH + 64] = L"Choose the program to open this file with: ";
	lstrcpynW(text + lstrlenW(text), file_part(request->pcszFile), MAX_PATH);
	find_programs(&self.list, self.extension, TRUE);
	template_begin(made, L"Open With", 220, 176);
	template_item(made, CLASS_STATIC, text, 100, SS_LEFT | SS_NOPREFIX, 7, 7, 206, 18);
	template_item(made, CLASS_LISTBOX, L"", ID_LIST, LBS_NOTIFY | WS_BORDER | WS_VSCROLL | WS_TABSTOP, 7, 28, 206, 102);
	template_item(made, CLASS_BUTTON, L"&Always use this program for this kind of file", ID_ALWAYS, BS_AUTOCHECKBOX | WS_TABSTOP, 7, 135, 206, 10);
	template_item(made, CLASS_BUTTON, L"&Browse...", ID_BROWSE, WS_TABSTOP, 7, 155, 50, 14);
	template_item(made, CLASS_BUTTON, L"OK", IDOK, BS_DEFPUSHBUTTON | WS_TABSTOP, 109, 155, 50, 14);
	template_item(made, CLASS_BUTTON, L"Cancel", IDCANCEL, WS_TABSTOP, 163, 155, 50, 14);
	const INT_PTR answer = DialogBoxIndirectParamW(GetModuleHandleW(NULL), (const DLGTEMPLATE *)made->words, window, open_as_proc, (LPARAM)&self);
	HRESULT status = answer == IDOK ? S_OK : answer == IDCANCEL ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : E_FAIL;
	if (SUCCEEDED(status) && self.always)
		status = make_default(&self.chosen, self.extension);
	if (SUCCEEDED(status) && request->oaifInFlags & OAIF_EXEC)
		status = open_with(&self.chosen, request->pcszFile);
	free_choices(&self.list);
	HeapFree(GetProcessHeap(), 0, made);
	return status;
}
