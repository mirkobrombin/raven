/* What kernel32 does on files and names without the system's help: writing resources into an executable, the streams and backup of a
 * file, the settings of a serial port as text, and the names of app packages. Answers 0, or the number of the check that failed. */
#include <windows.h>
#include <appmodel.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static BOOL same(const WCHAR *left, const WCHAR *right) { return !lstrcmpW(left, right); }

static BOOL has_resource(const WCHAR *path, const WCHAR *type, const WCHAR *name, const char *text)
{
	const HMODULE module = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE);
	const HRSRC found = module ? FindResourceW(module, name, type) : NULL;
	const char *data = found ? LockResource(LoadResource(module, found)) : NULL;
	BOOL matches = data && (int)SizeofResource(module, found) == lstrlenA(text);
	for (int index = 0; matches && text[index]; ++index)
		matches = data[index] == text[index];
	if (module)
		FreeLibrary(module);
	return matches;
}

static int run_copy(const WCHAR *path)
{
	STARTUPINFOW startup = {.cb = sizeof startup};
	PROCESS_INFORMATION process;
	WCHAR line[MAX_PATH + 8];
	DWORD code = 0;
	lstrcpyW(line, path);
	lstrcatW(line, L" copy");
	if (!CreateProcessW(path, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
		return -1;
	WaitForSingleObject(process.hProcess, 60000);
	GetExitCodeProcess(process.hProcess, &code);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return (int)code;
}

static int check_resources(void)
{
	static char large[20000];
	WCHAR self[MAX_PATH], path[MAX_PATH];
	CHECK(GetModuleFileNameW(NULL, self, MAX_PATH) && GetTempPathW(MAX_PATH, path));
	lstrcatW(path, L"raven-resources.exe");
	CHECK(CopyFileW(self, path, FALSE));
	HANDLE update = BeginUpdateResourceW(path, FALSE);
	CHECK(update);
	CHECK(UpdateResourceW(update, L"Texts", L"first", 0x409, "one", 3));
	CHECK(UpdateResourceW(update, (const WCHAR *)RT_RCDATA, MAKEINTRESOURCEW(7), 0x409, "seven", 5));
	CHECK(UpdateResourceW(update, L"#10", L"#3", 0x409, "three", 5));
	CHECK(EndUpdateResourceW(update, FALSE));
	CHECK(has_resource(path, L"TEXTS", L"FIRST", "one"));
	CHECK(has_resource(path, (const WCHAR *)RT_RCDATA, MAKEINTRESOURCEW(7), "seven"));
	CHECK(has_resource(path, (const WCHAR *)RT_RCDATA, MAKEINTRESOURCEW(3), "three"));
	/* A second update keeps what is there, replaces, takes out and makes the section grow. */
	for (SIZE_T index = 0; index < sizeof large - 1; ++index)
		large[index] = (char)('a' + index % 26);
	CHECK((update = BeginUpdateResourceA("C:\\nothing.exe", FALSE)) == NULL && GetLastError() == ERROR_FILE_NOT_FOUND);
	CHECK((update = BeginUpdateResourceW(path, FALSE)) != NULL);
	CHECK(UpdateResourceA(update, "Texts", "second", 0x409, large, sizeof large - 1));
	CHECK(UpdateResourceW(update, (const WCHAR *)RT_RCDATA, MAKEINTRESOURCEW(7), 0x409, NULL, 0));
	CHECK(!UpdateResourceW(update, (const WCHAR *)RT_RCDATA, MAKEINTRESOURCEW(8), 0x409, NULL, 0));
	CHECK(EndUpdateResourceW(update, FALSE));
	CHECK(has_resource(path, L"TEXTS", L"SECOND", large) && has_resource(path, L"TEXTS", L"FIRST", "one"));
	CHECK(!has_resource(path, (const WCHAR *)RT_RCDATA, MAKEINTRESOURCEW(7), "seven"));
	CHECK((update = BeginUpdateResourceW(path, TRUE)) != NULL);
	CHECK(EndUpdateResourceW(update, TRUE));
	CHECK(has_resource(path, L"TEXTS", L"FIRST", "one"));
	/* The program still runs. */
	CHECK(run_copy(path) == 77);
	CHECK(DeleteFileW(path));
	return 0;
}
