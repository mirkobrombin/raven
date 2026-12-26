/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the names of shell32.dll that stand for calls of the system or for another of its own, from before each had two forms. */
#include "items.h"
#include <userenv.h>

/* ---- names without a letter ---- */

/* The headers make these the names of one of the two forms. */
#undef ShellExecuteEx
#undef Shell_NotifyIcon
#undef DragQueryFile
#undef SHGetPathFromIDList
#undef DoEnvironmentSubst
#undef IsLFNDrive
#undef ILCreateFromPath

BOOL WINAPI ShellExecuteEx(SHELLEXECUTEINFOA *info)
{
	__typeof__(&ShellExecuteExA) call = raven_system_call("ShellExecuteExA");
	return call && call(info);
}

BOOL WINAPI Shell_NotifyIcon(DWORD what, NOTIFYICONDATAA *data)
{
	__typeof__(&Shell_NotifyIconA) call = raven_system_call("Shell_NotifyIconA");
	return call && call(what, data);
}

UINT WINAPI DragQueryFile(HDROP drop, UINT index, LPSTR file, UINT room)
{
	__typeof__(&DragQueryFileA) call = raven_system_call("DragQueryFileA");
	return call ? call(drop, index, file, room) : 0;
}

BOOL WINAPI SHGetPathFromIDList(PCIDLIST_ABSOLUTE list, LPSTR path)
{
	__typeof__(&SHGetPathFromIDListA) call = raven_system_call("SHGetPathFromIDListA");
	return call && call(list, path);
}

DWORD WINAPI DoEnvironmentSubst(LPSTR text, UINT room) { return DoEnvironmentSubstA(text, room); }
BOOL WINAPI IsLFNDrive(LPCSTR path) { return IsLFNDriveA(path); }
PIDLIST_ABSOLUTE WINAPI ILCreateFromPath(PCWSTR path) { return ILCreateFromPathW(path); }
BOOL WINAPI SHGetDiskFreeSpaceA(LPCSTR folder, ULARGE_INTEGER *own, ULARGE_INTEGER *all, ULARGE_INTEGER *left) { return GetDiskFreeSpaceExA(folder, own, all, left); }

/* ---- the registry ---- */

LONG WINAPI SHRegOpenKeyA(HKEY key, LPCSTR name, HKEY *out) { return RegOpenKeyA(key, name, out); }
LONG WINAPI SHRegOpenKeyW(HKEY key, LPCWSTR name, HKEY *out) { return RegOpenKeyW(key, name, out); }
LONG WINAPI SHRegCloseKey(HKEY key) { return RegCloseKey(key); }
LONG WINAPI SHRegDeleteKeyW(HKEY key, LPCWSTR name) { return RegDeleteKeyW(key, name); }
LONG WINAPI SHRegQueryValueA(HKEY key, LPCSTR name, LPSTR data, LONG *size) { return RegQueryValueA(key, name, data, size); }
LONG WINAPI SHRegQueryValueW(HKEY key, LPCWSTR name, LPWSTR data, LONG *size) { return RegQueryValueW(key, name, data, size); }
LONG WINAPI SHRegQueryValueExA(HKEY key, LPCSTR name, DWORD *reserved, DWORD *kind, BYTE *data, DWORD *size) { return RegQueryValueExA(key, name, reserved, kind, data, size); }
LONG WINAPI SHRegQueryValueExW(HKEY key, LPCWSTR name, DWORD *reserved, DWORD *kind, BYTE *data, DWORD *size) { return RegQueryValueExW(key, name, reserved, kind, data, size); }

/* ---- folders and files ---- */

DWORD WINAPI SheChangeDirA(LPSTR path) { return SetCurrentDirectoryA(path) ? ERROR_SUCCESS : GetLastError(); }
DWORD WINAPI SheChangeDirW(LPWSTR path) { return SetCurrentDirectoryW(path) ? ERROR_SUCCESS : GetLastError(); }

/* The folder a drive is at, from 1 for A; 0 is the one the program is at. */
DWORD WINAPI SheGetDirW(DWORD drive, LPWSTR path)
{
	WCHAR name[] = L"A:.";
	if (!drive)
		return GetCurrentDirectoryW(MAX_PATH, path) ? ERROR_SUCCESS : GetLastError();
	name[0] = (WCHAR)(L'A' + drive - 1);
	return GetFullPathNameW(name, MAX_PATH, path, NULL) ? ERROR_SUCCESS : GetLastError();
}

DWORD WINAPI SheGetDirA(DWORD drive, LPSTR path)
{
	WCHAR wide[MAX_PATH] = L"";
	const DWORD status = SheGetDirW(drive, wide);
	WideCharToMultiByte(CP_ACP, 0, wide, -1, path, MAX_PATH, NULL, NULL);
	return status;
}

int WINAPI IsNetDrive(int drive)
{
	WCHAR root[] = L"A:\\";
	root[0] += (WCHAR)drive;
	return GetDriveTypeW(root) == DRIVE_REMOTE;
}

BOOL WINAPI Win32DeleteFile(LPCWSTR path)
{
	if (!DeleteFileW(path))
		return FALSE;
	SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, path, NULL);
	return TRUE;
}

HRESULT WINAPI SHPathPrepareForWriteA(HWND window, IUnknown *modeless, LPCSTR path, DWORD flags)
{
	__typeof__(&SHPathPrepareForWriteW) call = raven_system_call("SHPathPrepareForWriteW");
	WCHAR wide[MAX_PATH];
	if (!call || (path && !MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH)))
		return E_FAIL;
	return call(window, modeless, path ? wide : NULL, flags);
}

HRESULT WINAPI SHGetFolderPathEx(REFKNOWNFOLDERID folder, DWORD flags, HANDLE token, LPWSTR path, UINT room)
{
	__typeof__(&SHGetKnownFolderPath) call = raven_system_call("SHGetKnownFolderPath");
	WCHAR *found = NULL;
	if (!path || !room)
		return E_INVALIDARG;
	*path = 0;
	HRESULT status = call ? call(folder, flags, token, &found) : E_FAIL;
	if (SUCCEEDED(status) && (UINT)lstrlenW(found) >= room)
		status = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
	/* What fits is there also when not all does. */
	if (found)
		lstrcpynW(path, found, (int)room);
	CoTaskMemFree(found);
	return status;
}

/* ---- programs from a command line ---- */

/* Whether a line names an address, SCHEME:..., and not a file: a drive has one letter. */
static BOOL is_address(const WCHAR *line)
{
	const WCHAR *at;
	while (*line == ' ' || *line == '"')
		++line;
	for (at = line; IsCharAlphaNumericW(*at) || *at == '+' || *at == '-' || *at == '.'; ++at)
		;
	return *at == ':' && at - line > 1;
}

/* rundll32 shell32.dll,ShellExec_RunDLL file arguments. The desktop hands addresses in this way, so they come from outside the sandbox:
 * the runtime's own form of the call checks them, whatever they hold. */
void WINAPI ShellExec_RunDLLW(HWND window, HINSTANCE instance, LPWSTR line, int show)
{
	if (is_address(line)) {
		const HMODULE host = LoadLibraryW(L"ravenhost.dll");
		void (WINAPI *const checked)(LPCWSTR, int) = host ? (void *)GetProcAddress(host, "RavenOpenAddress") : NULL;
		if (checked)
			checked(line, show);
		return;
	}
	__typeof__(&ShellExecuteExW) call = raven_system_call("ShellExecuteExW");
	WCHAR *const file = LocalAlloc(LMEM_FIXED, ((SIZE_T)lstrlenW(line) + 1) * sizeof(WCHAR));
	if (!call || !file)
		return;
	lstrcpyW(file, line);
	WCHAR *const rest = PathGetArgsW(file);
	SHELLEXECUTEINFOW info = {.cbSize = sizeof info, .hwnd = window, .lpFile = file, .lpParameters = *rest ? rest : NULL, .nShow = show};
	if (*rest)
		rest[-1] = 0;
	PathUnquoteSpacesW(file);
	call(&info);
	LocalFree(file);
}

void WINAPI ShellExec_RunDLLA(HWND window, HINSTANCE instance, LPSTR line, int show)
{
	const int room = MultiByteToWideChar(CP_ACP, 0, line, -1, NULL, 0);
	WCHAR *const wide = LocalAlloc(LMEM_FIXED, (SIZE_T)room * sizeof(WCHAR));
	if (!wide)
		return;
	MultiByteToWideChar(CP_ACP, 0, line, -1, wide, room);
	ShellExec_RunDLLW(window, instance, wide, show);
	LocalFree(wide);
}

void WINAPI ShellExec_RunDLL(HWND window, HINSTANCE instance, LPSTR line, int show) { ShellExec_RunDLLA(window, instance, line, show); }

/* ---- objects ---- */

/* The class is named by its text or by itself. */
HRESULT WINAPI SHCoCreateInstance(LPCWSTR text, const CLSID *class, IUnknown *outer, REFIID iid, void **out)
{
	CLSID named;
	*out = NULL;
	const HRESULT status = text ? CLSIDFromString(text, &named) : S_OK;
	return SUCCEEDED(status) ? CoCreateInstance(text ? &named : class, outer, CLSCTX_INPROC_SERVER, iid, out) : status;
}

HRESULT WINAPI SHCreateStdEnumFmtEtc(UINT count, const FORMATETC *formats, IEnumFORMATETC **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return raven_enum_formats(formats, count, out);
}

BOOL WINAPI RegenerateUserEnvironment(void **environment, BOOL use)
{
	__typeof__(&CreateEnvironmentBlock) make = (void *)GetProcAddress(LoadLibraryW(L"userenv.dll"), "CreateEnvironmentBlock");
	HANDLE token;
	void *made = NULL;
	if (!make || !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token))
		return FALSE;
	const BOOL done = make(&made, token, FALSE);
	CloseHandle(token);
	if (done && environment)
		*environment = made;
	if (done && use)
		SetEnvironmentStringsW(made);
	return done;
}
