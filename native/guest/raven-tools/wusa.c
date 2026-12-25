/* wusa.exe: WUSA update.msu [/QUIET] [/NORESTART] [/EXTRACT:folder], which adds the updates setups bring. An .msu is a cabinet with the cabinets of the
   update in it, and each of these goes to DISM, which adds servicing packages. The exit code is 0, or 3010 when Windows would start again. */

#include "tool.h"

static DWORD run(const WCHAR *before, const WCHAR *file, const WCHAR *after)
{
	struct Text line = {0};
	STARTUPINFOW about = {sizeof about};
	PROCESS_INFORMATION made;
	DWORD code = ERROR_GEN_FAILURE;
	text_put(&line, before);
	text_put(&line, file);
	text_put(&line, after);
	if (!CreateProcessW(NULL, line.data, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &about, &made))
		return GetLastError();
	WaitForSingleObject(made.hProcess, INFINITE);
	GetExitCodeProcess(made.hProcess, &code);
	CloseHandle(made.hThread);
	CloseHandle(made.hProcess);
	release(line.data);
	return code;
}

static void clear_folder(const WCHAR *folder)
{
	WIN32_FIND_DATAW about;
	const HANDLE all = FindFirstFileW(joined(folder, L"*"), &about);
	if (all != INVALID_HANDLE_VALUE) {
		do {
			if (!(about.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
				DeleteFileW(joined(folder, about.cFileName));
		} while (FindNextFileW(all, &about));
		FindClose(all);
	}
	RemoveDirectoryW(folder);
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	const WCHAR *update = NULL, *to = NULL;
	WCHAR temporary[MAX_PATH], *folder, *pattern;
	BOOL quiet = FALSE, take_back = FALSE;
	WIN32_FIND_DATAW about;
	DWORD result = 0, found = 0;
	struct Text tail = {0};
	start_tool();
	read_arguments(&arguments);
	for (DWORD index = 0; index < arguments.count; ++index) {
		const WCHAR *const one = arguments.items[index];
		if (!is_switch(one))
			update = one;
		else if (switch_is(one, L"/QUIET"))
			quiet = TRUE;
		else if (switch_is(one, L"/UNINSTALL"))
			take_back = TRUE;
		else if (starts(one, L"/EXTRACT:"))
			to = one + 9;
	}
	/* Updates are not taken back; the one asked for is not installed as Windows Update's are. */
	if (take_back)
		ExitProcess(0x80240017);
	if (!update || GetFileAttributesW(update) == INVALID_FILE_ATTRIBUTES) {
		if (!quiet)
			MessageBoxW(NULL, L"Usage: wusa <update.msu> [/quiet] [/norestart] [/extract:<folder>]", L"Windows Update Standalone Installer", MB_ICONINFORMATION);
		ExitProcess(update ? ERROR_FILE_NOT_FOUND : ERROR_INVALID_PARAMETER);
	}
	if (to) {
		folder = full_path(to);
	} else {
		GetTempPathW(MAX_PATH - 40, temporary);
		wsprintfW(temporary + length(temporary), L"raven-wusa-%u", GetCurrentProcessId());
		folder = temporary;
	}
	CreateDirectoryW(folder, NULL);
	text_put(&tail, L"\" -F:* \"");
	text_put(&tail, folder);
	text_char(&tail, L'"');
	result = run(L"expand.exe \"", update, tail.data);
	if (to || result)
		ExitProcess(result);
	pattern = joined(folder, L"*.cab");
	const HANDLE all = FindFirstFileW(pattern, &about);
	if (all != INVALID_HANDLE_VALUE) {
		do {
			/* The list for the scan is no package. */
			if (equal(about.cFileName, L"WSUSSCAN.cab"))
				continue;
			++found;
			const DWORD code = run(L"dism.exe /Online /Quiet /NoRestart /Add-Package /PackagePath:\"", joined(folder, about.cFileName), L"\"");
			if (code && (!result || result == ERROR_SUCCESS_REBOOT_REQUIRED))
				result = code;
		} while (FindNextFileW(all, &about));
		FindClose(all);
	}
	clear_folder(folder);
	if (!found)
		result = 0x80240017;
	if (!quiet)
		MessageBoxW(NULL, result && result != ERROR_SUCCESS_REBOOT_REQUIRED ? L"The update is not applicable to your computer." : L"Installation complete.",
			L"Windows Update Standalone Installer", result && result != ERROR_SUCCESS_REBOOT_REQUIRED ? MB_ICONEXCLAMATION : MB_ICONINFORMATION);
	ExitProcess(result);
	return 0;
}
