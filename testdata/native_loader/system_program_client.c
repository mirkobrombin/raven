// A program that lies in the system directory, as msiexec.exe does, gets the system's libraries: the files that carry their names beside it
// are no copies of its own. The client copies itself there and runs again. Returns 0, or the number of the check that failed.
#include <windows.h>
#include <winver.h>

/* Whether a file lies in the system directory, which has another name in the path of a 32-bit program there. */
static BOOL lies_there(WCHAR *file)
{
	WCHAR folder[MAX_PATH];
	WCHAR *name = file + lstrlenW(file);
	while (name > file && *name != '\\')
		--name;
	*name = 0;
	const BOOL there = (GetSystemDirectoryW(folder, MAX_PATH) && !lstrcmpiW(file, folder)) ||
		(GetSystemWow64DirectoryW(folder, MAX_PATH) && !lstrcmpiW(file, folder));
	*name = '\\';
	return there;
}

static int run_there(const WCHAR *self)
{
	WCHAR there[MAX_PATH];
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION process;
	DWORD code = 1;
	GetSystemDirectoryW(there, MAX_PATH);
	lstrcatW(there, L"\\raven-system-program.exe");
	if (!CopyFileW(self, there, FALSE))
		return 2;
	if (!CreateProcessW(there, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
		return 3;
	WaitForSingleObject(process.hProcess, 30000);
	GetExitCodeProcess(process.hProcess, &code);
	DeleteFileW(there);
	return code;
}

int raven_entry(void)
{
	WCHAR self[MAX_PATH];
	DWORD unused;
	if (!GetModuleFileNameW(NULL, self, MAX_PATH))
		return 1;
	if (!lies_there(self))
		return run_there(self);
	if (!GetFileVersionInfoSizeW(L"kernel32.dll", &unused))
		return 10;
	SetLastError(0);
	if (GetFileVersionInfoSizeW(self, &unused))
		return 11;
	/* The program has no version resource, and is told so. */
	return GetLastError() == ERROR_RESOURCE_TYPE_NOT_FOUND ? 0 : 12;
}
