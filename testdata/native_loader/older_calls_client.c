#include <windows.h>
#include <dbghelp.h>
#include <winnetwk.h>

/* Calls that older programs make and their narrow forms: the environment block, WinExec, the widths of characters, the loaded modules,
   the scale of a device, network drives and what a program may not do to the computer. The program started by WinExec is this one. */

typedef struct {
	unsigned int count;
	DWORD64 first;
	ULONG size;
	int named;
} walk;

static BOOL CALLBACK count_modules(PCSTR name, DWORD64 base, ULONG size, void *context)
{
	walk *seen = context;
	if (!seen->count++) {
		seen->first = base;
		seen->size = size;
	}
	const int length = lstrlenA(name);
	if (length > 12 && !lstrcmpiA(name + length - 12, "kernel32.dll"))
		seen->named = 1;
	return TRUE;
}

static BOOL CALLBACK stop_at_once(PCWSTR name, DWORD64 base, ULONG size, void *context)
{
	(void)base;
	(void)size;
	++*(unsigned int *)context;
	return name == NULL;
}

static int environment(void)
{
	if (!SetEnvironmentVariableW(L"RAVEN_OLDER", L"caf\u00e9"))
		return 1;
	char *(WINAPI *strings)(void) = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetEnvironmentStrings");
	char *block = strings ? strings() : NULL;
	if (!block)
		return 2;
	int found = 0;
	for (const char *entry = block; *entry; entry += lstrlenA(entry) + 1)
		if (!lstrcmpA(entry, "RAVEN_OLDER=caf\xe9"))
			found = 1;
	if (!FreeEnvironmentStringsA(block))
		return 3;
	return found ? 0 : 4;
}

static int started_program(void)
{
	WCHAR marker[MAX_PATH];
	char line[2 * MAX_PATH];
	const DWORD directory = GetTempPathW(MAX_PATH, marker);
	if (!directory || directory > MAX_PATH - 32)
		return 1;
	lstrcatW(marker, L"raven-winexec.txt");
	DeleteFileW(marker);
	SetEnvironmentVariableW(L"RAVEN_MARKER", marker);
	line[0] = '"';
	const DWORD length = GetModuleFileNameA(NULL, line + 1, MAX_PATH);
	lstrcpyA(line + 1 + length, "\" child");
	if (WinExec(line, SW_HIDE) <= 31)
		return 2;
	for (unsigned int turn = 0; turn < 200; ++turn, Sleep(50)) {
		HANDLE file = CreateFileW(marker, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
		char shown = 0;
		DWORD read = 0;
		if (file == INVALID_HANDLE_VALUE)
			continue;
		ReadFile(file, &shown, 1, &read, NULL);
		CloseHandle(file);
		if (!read)
			continue;
		DeleteFileW(marker);
		return shown == '0' + SW_HIDE ? 0 : 3;
	}
	return 4;
}

/* What the started program does: the show command it was given goes into the marker file. */
static int started_child(void)
{
	WCHAR marker[MAX_PATH];
	STARTUPINFOW startup;
	if (!GetEnvironmentVariableW(L"RAVEN_MARKER", marker, MAX_PATH))
		return 1;
	GetStartupInfoW(&startup);
	const char shown = startup.dwFlags & STARTF_USESHOWWINDOW ? (char)('0' + startup.wShowWindow) : '?';
	HANDLE file = CreateFileW(marker, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	DWORD written;
	WriteFile(file, &shown, 1, &written, NULL);
	CloseHandle(file);
	return 0;
}
