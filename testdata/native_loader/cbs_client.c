#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* dism /Online /Add-Package with the servicing package cbs_fixtures.py writes beside this program, as the .NET Framework 4.8.1 setup
   installs its update on Windows 10: the components of the package meant for a client land with their files, links and registry
   values, in the 32-bit places for the x86 one, the package meant only for servers does not, and the package is recorded as
   installed. The exit code names the first check that failed. */

static int file_holds(const WCHAR *path, const char *text)
{
	char buffer[64];
	DWORD done = 0;
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return 0;
	ReadFile(file, buffer, sizeof buffer - 1, &done, NULL);
	CloseHandle(file);
	buffer[done] = 0;
	return !lstrcmpA(buffer, text);
}

static int value(HKEY root, REGSAM view, const WCHAR *key, const WCHAR *name, DWORD type, const void *expected, DWORD size)
{
	BYTE data[256];
	DWORD found = 0, length = sizeof data;
	if (RegGetValueW(root, key, name, RRF_RT_ANY | RRF_NOEXPAND | (view == KEY_WOW64_32KEY ? RRF_SUBKEY_WOW6432KEY : RRF_SUBKEY_WOW6464KEY),
			&found, data, &length))
		return 0;
	if (found != type || length != size)
		return 0;
	for (DWORD at = 0; at < size; ++at)
		if (data[at] != ((const BYTE *)expected)[at])
			return 0;
	return 1;
}

int raven_entry(void)
{
	WCHAR program[MAX_PATH], line[2 * MAX_PATH], windows[MAX_PATH], path[MAX_PATH];
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION process;
	DWORD code = 1;
	WCHAR *slash = program;
	GetModuleFileNameW(NULL, program, MAX_PATH);
	for (WCHAR *at = program; *at; ++at)
		if (*at == L'\\')
			slash = at;
	*slash = 0;
	wsprintfW(line, L"dism.exe /quiet /norestart /online /add-package /packagepath:\"%s\\KB1234567-x64.cab\"", program);
	if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
		return 1;
	WaitForSingleObject(process.hProcess, INFINITE);
	GetExitCodeProcess(process.hProcess, &code);
	if (code)
		return 2;
	GetWindowsDirectoryW(windows, MAX_PATH);
	wsprintfW(path, L"%s\\Microsoft.NET\\Framework64\\v4.0.30319\\Raven.Cbs.dll", windows);
	if (!file_holds(path, "raven cbs 64"))
		return 3;
	wsprintfW(path, L"%s\\Microsoft.NET\\assembly\\GAC_MSIL\\Raven.Cbs\\v4.0_1.0.0.0__b03f5f7f11d50a3a\\Raven.Cbs.dll", windows);
	if (!file_holds(path, "raven cbs 64"))
		return 4;
	/* An assembly the 64-bit global assembly cache keeps a copy of. */
	wsprintfW(path, L"%s\\Microsoft.NET\\assembly\\GAC_64\\Raven.Cbs.Native\\v4.0_4.0.0.0__b03f5f7f11d50a3a\\Raven.Cbs.Native.dll", windows);
	if (!file_holds(path, "raven cbs native"))
		return 13;
	wsprintfW(path, L"%s\\Microsoft.NET\\Framework\\v4.0.30319\\Raven.Cbs.dll", windows);
	if (!file_holds(path, "raven cbs 32"))
		return 5;
	wsprintfW(path, L"%s\\Raven\\server.txt", windows);
	if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
		return 6;
	const WCHAR *key = L"SOFTWARE\\Raven\\Cbs";
	wsprintfW(path, L"%s\\Microsoft.NET\\Framework64\\", windows);
	const DWORD release = 533325, flags = 0x10, wow = 1;
	if (!value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, key, L"Path", REG_SZ, path, (lstrlenW(path) + 1) * sizeof(WCHAR)))
		return 7;
	if (!value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, key, L"Release", REG_DWORD, &release, 4) ||
		!value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, key, L"Flags", REG_DWORD, &flags, 4))
		return 8;
	if (!value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, key, L"Names", REG_MULTI_SZ, L"a b\0\0c\0", 8 * sizeof(WCHAR)) ||
		!value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, key, L"Types", REG_BINARY, "\x01\x02\xff", 3) ||
		!value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, key, L"Home", REG_EXPAND_SZ, L"%SystemRoot%\\Raven", 19 * sizeof(WCHAR)))
		return 9;
	/* "$$(assembly.empty)(...)" is MSBuild's own "$(...)". */
	const WCHAR tools[] = L"$(Registry:HKEY_LOCAL_MACHINE\\SOFTWARE\\Raven@Folder)";
	if (!value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, key, L"Tools", REG_SZ, tools, sizeof tools))
		return 14;
	if (!value(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, key, L"Wow", REG_DWORD, &wow, 4) ||
		value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, key, L"Wow", REG_DWORD, &wow, 4))
		return 10;
	if (!value(HKEY_CLASSES_ROOT, KEY_WOW64_64KEY, L"Raven.Cbs", NULL, REG_SZ, L"Raven & CBS", 12 * sizeof(WCHAR)))
		return 11;
	const DWORD installed = 0x70;
	if (!value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Component Based Servicing\\Packages\\"
			L"Package_for_KB1234567~31bf3856ad364e35~amd64~~10.0.1.0", L"CurrentState", REG_DWORD, &installed, 4))
		return 12;
	return 0;
}
