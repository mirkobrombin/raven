/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the small windows and programs the shell opens for others, the counts of unread mail it keeps, and folders and
 * lists put together. */
#include "items.h"
#include <commdlg.h>

/* ---- windows ---- */

/* "title#line" names the program and what stands above its own text. */
int WINAPI ShellAboutW(HWND window, LPCWSTR about, LPCWSTR other, HICON icon)
{
	WCHAR title[256], line[256] = L"", text[1024];
	lstrcpynW(title, about ? about : L"", ARRAYSIZE(title));
	WCHAR *const split = StrChrW(title, '#');
	if (split) {
		lstrcpynW(line, split + 1, ARRAYSIZE(line));
		*split = 0;
	}
	lstrcpynW(text, *line ? line : title, ARRAYSIZE(line));
	if (other) {
		lstrcatW(text, L"\n\n");
		lstrcpynW(text + lstrlenW(text), other, ARRAYSIZE(text) - lstrlenW(text));
	}
	return MessageBoxW(window, text, title, MB_OK | (icon ? 0 : MB_ICONINFORMATION)) != 0;
}

static WCHAR *widened(LPCSTR text, WCHAR *out, int room)
{
	out[0] = 0;
	if (!text)
		return NULL;
	MultiByteToWideChar(CP_ACP, 0, text, -1, out, room);
	out[room - 1] = 0;
	return out;
}

int WINAPI ShellAboutA(HWND window, LPCSTR about, LPCSTR other, HICON icon)
{
	WCHAR title[512], text[512];
	return ShellAboutW(window, widened(about, title, ARRAYSIZE(title)), widened(other, text, ARRAYSIZE(text)), icon);
}

/* What rundll32.exe is told to open: a page of the control panel, or a file whose program is still to be chosen. */
void WINAPI Control_RunDLLW(HWND window, HINSTANCE module, LPCWSTR command, int show)
{
	HINSTANCE (WINAPI *run)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT) = raven_system_call("ShellExecuteW");
	if (run)
		run(window, NULL, L"control.exe", command && *command ? command : NULL, NULL, show);
}

void WINAPI Control_RunDLLA(HWND window, HINSTANCE module, LPCSTR command, int show)
{
	WCHAR wide[1024];
	Control_RunDLLW(window, module, widened(command, wide, ARRAYSIZE(wide)), show);
}

#undef Control_RunDLL
void WINAPI Control_RunDLL(HWND window, HINSTANCE module, LPCSTR command, int show) { Control_RunDLLA(window, module, command, show); }

void WINAPI OpenAs_RunDLLW(HWND window, HINSTANCE module, LPCWSTR file, int show)
{
	const OPENASINFO request = {file, NULL, OAIF_ALLOW_REGISTRATION | OAIF_EXEC};
	SHOpenWithDialog(window, &request);
}

void WINAPI OpenAs_RunDLLA(HWND window, HINSTANCE module, LPCSTR file, int show)
{
	WCHAR wide[MAX_PATH];
	OpenAs_RunDLLW(window, module, widened(file, wide, ARRAYSIZE(wide)), show);
}

#undef OpenAs_RunDLL
void WINAPI OpenAs_RunDLL(HWND window, HINSTANCE module, LPCSTR file, int show) { OpenAs_RunDLLA(window, module, file, show); }

int WINAPI RestartDialogEx(HWND window, PCWSTR prompt, DWORD how, DWORD reason)
{
	WCHAR text[1024];
	lstrcpynW(text, prompt ? prompt : L"", ARRAYSIZE(text) - 64);
	lstrcatW(text, how & (EWX_SHUTDOWN | EWX_POWEROFF) ? L"Do you want to shut down now?" : L"Do you want to restart your computer now?");
	const int answer = MessageBoxW(window, text, L"System Settings Change", MB_YESNO | MB_ICONQUESTION);
	if (answer == IDYES)
		ExitWindowsEx(how, reason);
	return answer;
}

int WINAPI RestartDialog(HWND window, PCWSTR prompt, DWORD how) { return RestartDialogEx(window, prompt, how, 0); }

BOOL WINAPI GetFileNameFromBrowse(HWND window, PWSTR path, UINT room, PCWSTR folder, PCWSTR extension, PCWSTR filters, PCWSTR title)
{
	OPENFILENAMEW request = {.lStructSize = sizeof request, .hwndOwner = window, .lpstrFile = path, .nMaxFile = room, .lpstrInitialDir = folder,
		.lpstrDefExt = extension, .lpstrFilter = filters, .lpstrTitle = title,
		.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR};
	return GetOpenFileNameW(&request);
}

/* ---- unread mail ---- */

#define MAIL_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\UnreadMail"

static LONG mail_account(HKEY user, LPCWSTR address, BOOL make, HKEY *out)
{
	WCHAR path[512] = MAIL_KEY L"\\";
	if (lstrlenW(path) + lstrlenW(address) >= (int)ARRAYSIZE(path))
		return ERROR_INVALID_PARAMETER;
	lstrcatW(path, address);
	return make ? RegCreateKeyExW(user, path, 0, NULL, 0, KEY_WRITE, NULL, out, NULL) : RegOpenKeyExW(user, path, 0, KEY_READ, out);
}

HRESULT WINAPI SHSetUnreadMailCountW(LPCWSTR address, DWORD count, LPCWSTR program)
{
	HKEY key;
	FILETIME now;
	if (!address || !program)
		return E_INVALIDARG;
	LONG status = mail_account(HKEY_CURRENT_USER, address, TRUE, &key);
	if (status)
		return HRESULT_FROM_WIN32(status);
	GetSystemTimeAsFileTime(&now);
	status = RegSetValueExW(key, L"MessageCount", 0, REG_DWORD, (const BYTE *)&count, sizeof count);
	if (!status)
		status = RegSetValueExW(key, L"TimeStamp", 0, REG_BINARY, (const BYTE *)&now, sizeof now);
	if (!status)
		status = RegSetValueExW(key, L"Application", 0, REG_SZ, (const BYTE *)program, (lstrlenW(program) + 1) * sizeof(WCHAR));
	RegCloseKey(key);
	return HRESULT_FROM_WIN32(status);
}

/* Without an address the counts of all accounts are added up; a time asked for leaves out what came before it. */
HRESULT WINAPI SHGetUnreadMailCountW(HKEY user, LPCWSTR address, DWORD *count, FILETIME *time, LPWSTR program, int room)
{
	HKEY key;
	DWORD total = 0;
	if (!user)
		user = HKEY_CURRENT_USER;
	if (!address) {
		WCHAR name[256];
		if (program)
			return E_INVALIDARG;
		for (DWORD index = 0; SUCCEEDED(SHEnumerateUnreadMailAccountsW(user, index, name, ARRAYSIZE(name))); ++index) {
			DWORD one = 0;
			FILETIME written = {0};
			if (SUCCEEDED(SHGetUnreadMailCountW(user, name, &one, &written, NULL, 0)) && (!time || CompareFileTime(&written, time) >= 0))
				total += one;
		}
		if (count)
			*count = total;
		return S_OK;
	}
	LONG status = mail_account(user, address, FALSE, &key);
	if (status)
		return HRESULT_FROM_WIN32(status);
	DWORD size = sizeof total;
	if (count && !(status = RegQueryValueExW(key, L"MessageCount", NULL, NULL, (BYTE *)&total, &size)))
		*count = total;
	size = sizeof *time;
	if (!status && time)
		status = RegQueryValueExW(key, L"TimeStamp", NULL, NULL, (BYTE *)time, &size);
	size = room * sizeof(WCHAR);
	if (!status && program)
		status = RegQueryValueExW(key, L"Application", NULL, NULL, (BYTE *)program, &size);
	RegCloseKey(key);
	return HRESULT_FROM_WIN32(status == ERROR_MORE_DATA ? ERROR_INSUFFICIENT_BUFFER : status);
}

HRESULT WINAPI SHEnumerateUnreadMailAccountsW(HKEY user, DWORD index, LPWSTR address, int room)
{
	HKEY key;
	DWORD length = room;
	LONG status = RegOpenKeyExW(user ? user : HKEY_CURRENT_USER, MAIL_KEY, 0, KEY_READ, &key);
	if (status)
		return HRESULT_FROM_WIN32(status);
	status = RegEnumKeyExW(key, index, address, &length, NULL, NULL, NULL, NULL);
	RegCloseKey(key);
	return HRESULT_FROM_WIN32(status);
}

/* ---- folders and lists ---- */

HRESULT WINAPI SHBindToFolderIDListParentEx(IShellFolder *root, PCUIDLIST_RELATIVE list, IBindCtx *context, REFIID iid, void **out, PCUITEMID_CHILD *last)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (last)
		*last = NULL;
	if (!list)
		return E_INVALIDARG;
	const PIDLIST_RELATIVE parent = ILClone(list);
	if (!parent)
		return E_OUTOFMEMORY;
	ILRemoveLastID(parent);
	const HRESULT result = SHBindToObject(root, parent, context, iid, out);
	CoTaskMemFree(parent);
	if (SUCCEEDED(result) && last)
		*last = ILFindLastID(list);
	return result;
}

HRESULT WINAPI SHBindToFolderIDListParent(IShellFolder *root, PCUIDLIST_RELATIVE list, REFIID iid, void **out, PCUITEMID_CHILD *last)
{
	return SHBindToFolderIDListParentEx(root, list, NULL, iid, out, last);
}

/* Lists made from a path alone say as much as any other here. */
HRESULT WINAPI SHGetRealIDL(IShellFolder *folder, PCUITEMID_CHILD simple, PITEMID_CHILD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = simple ? (PITEMID_CHILD)ILClone((PCUIDLIST_RELATIVE)simple) : NULL;
	return !simple ? E_INVALIDARG : *out ? S_OK : E_OUTOFMEMORY;
}

HRESULT WINAPI CIDLData_CreateFromIDArray(PCIDLIST_ABSOLUTE folder, UINT count, PCUIDLIST_RELATIVE_ARRAY items, IDataObject **out)
{
	return SHCreateDataObject(folder, count, (PCUITEMID_CHILD_ARRAY)items, NULL, &IID_IDataObject, (void **)out);
}

HRESULT WINAPI SHGetAttributesFromDataObject(IDataObject *data, DWORD mask, DWORD *attributes, UINT *count)
{
	IShellItemArray *items;
	DWORD found = 0, number = 0;
	if (attributes)
		*attributes = 0;
	if (count)
		*count = 0;
	if (!data)
		return S_OK;
	HRESULT result = SHCreateShellItemArrayFromDataObject(data, &IID_IShellItemArray, (void **)&items);
	if (FAILED(result))
		return S_FALSE;
	result = IShellItemArray_GetCount(items, &number);
	if (SUCCEEDED(result) && attributes)
		result = IShellItemArray_GetAttributes(items, SIATTRIBFLAGS_AND, mask, &found);
	IShellItemArray_Release(items);
	if (FAILED(result))
		return result;
	if (attributes)
		*attributes = found & mask;
	if (count)
		*count = number;
	return S_OK;
}

/* The source of a drag that has none of its own: the button let go drops, the other one and Escape give up. */
static HRESULT WINAPI source_query(IDropSource *self, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDropSource) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI source_count(IDropSource *self) { return 1; }

static HRESULT WINAPI source_goes_on(IDropSource *self, BOOL escaped, DWORD keys)
{
	if (escaped || (keys & (MK_LBUTTON | MK_RBUTTON)) == (MK_LBUTTON | MK_RBUTTON))
		return DRAGDROP_S_CANCEL;
	return keys & (MK_LBUTTON | MK_RBUTTON) ? S_OK : DRAGDROP_S_DROP;
}

static HRESULT WINAPI source_feedback(IDropSource *self, DWORD effect) { return DRAGDROP_S_USEDEFAULTCURSORS; }

static IDropSourceVtbl source_methods = {source_query, source_count, source_count, source_goes_on, source_feedback};

HRESULT WINAPI SHDoDragDrop(HWND window, IDataObject *data, IDropSource *source, DWORD allowed, DWORD *effect)
{
	static IDropSource usual = {&source_methods};
	return DoDragDrop(data, source ? source : &usual, allowed, effect);
}

/* ---- the rest ---- */

BOOL WINAPI SHTestTokenMembership(HANDLE token, ULONG group)
{
	SID_IDENTIFIER_AUTHORITY authority = {SECURITY_NT_AUTHORITY};
	PSID sid;
	BOOL member = FALSE;
	if (!AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID, group, 0, 0, 0, 0, 0, 0, &sid))
		return FALSE;
	if (!CheckTokenMembership(token, sid, &member))
		member = FALSE;
	FreeSid(sid);
	return member;
}

/* No file is kept from a server for when it is away, objects are not loaded into another program, and no picture of an icon is out of date. */
HRESULT WINAPI SHIsFileAvailableOffline(PCWSTR path, DWORD *status) { return E_INVALIDARG; }
HRESULT WINAPI SHLoadInProc(REFCLSID class) { return E_NOTIMPL; }
HRESULT WINAPI SHStartNetConnectionDialogW(HWND window, LPCWSTR remote, DWORD kind) { return HRESULT_FROM_WIN32(ERROR_NO_NETWORK); }
void WINAPI SHUpdateImageW(LPCWSTR file, int index, UINT flags, int image) {}
void WINAPI SHUpdateImageA(LPCSTR file, int index, UINT flags, int image) {}
void WINAPI SHUpdateRecycleBinIcon(void) {}
