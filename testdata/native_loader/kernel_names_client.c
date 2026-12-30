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

static int check_streams(void)
{
	WCHAR path[MAX_PATH], folder[MAX_PATH];
	WIN32_FIND_STREAM_DATA stream;
	BYTE backup[64];
	DWORD count, low, high;
	void *context = NULL;
	CHECK(GetTempPathW(MAX_PATH, folder));
	lstrcpyW(path, folder);
	lstrcatW(path, L"raven-streams.txt");
	HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	CHECK(file != INVALID_HANDLE_VALUE && WriteFile(file, "0123456789", 10, &count, NULL));
	CHECK(!SetFilePointer(file, 0, NULL, FILE_BEGIN));
	CHECK(BackupRead(file, backup, 22, &count, FALSE, FALSE, &context) && count == 22);
	CHECK(*(DWORD *)backup == BACKUP_DATA && *(DWORD *)(backup + 8) == 10 && backup[20] == '0' && backup[21] == '1');
	CHECK(BackupSeek(file, 3, 0, &low, &high, &context) && low == 3 && !high);
	CHECK(BackupRead(file, backup + 22, 42, &count, FALSE, FALSE, &context) && count == 5 && backup[22] == '5');
	CHECK(BackupRead(file, backup + 30, 34, &count, FALSE, FALSE, &context) && !count);
	CHECK(BackupRead(file, NULL, 0, &count, TRUE, FALSE, &context) && !context);
	/* The seven bytes read above, written as a stream of their own size. */
	*(DWORD *)(backup + 8) = 7;
	CHECK(!SetFilePointer(file, 0, NULL, FILE_BEGIN) && SetEndOfFile(file));
	CHECK(BackupWrite(file, backup, 25, &count, FALSE, FALSE, &context) && count == 25);
	CHECK(BackupWrite(file, backup + 25, 2, &count, FALSE, FALSE, &context) && count == 2);
	CHECK(BackupWrite(file, NULL, 0, &count, TRUE, FALSE, &context));
	CHECK(GetFileSize(file, NULL) == 7 && CloseHandle(file));
	const HANDLE search = FindFirstStreamW(path, FindStreamInfoStandard, &stream, 0);
	CHECK(search != INVALID_HANDLE_VALUE && same(stream.cStreamName, L"::$DATA") && stream.StreamSize.QuadPart == 7);
	CHECK(!FindNextStreamW(search, &stream) && GetLastError() == ERROR_HANDLE_EOF && FindClose(search));
	CHECK(FindFirstStreamW(folder, FindStreamInfoStandard, &stream, 0) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_HANDLE_EOF);
	CHECK(DeleteFileW(path));
	return 0;
}

static int check_serial(void)
{
	DCB settings = {.DCBlength = sizeof settings, .XonChar = 5};
	COMMTIMEOUTS timeouts = {0};
	CHECK(BuildCommDCBW(L"COM1:9600,n,8,1", &settings));
	CHECK(settings.BaudRate == 9600 && settings.ByteSize == 8 && settings.Parity == NOPARITY && settings.StopBits == ONESTOPBIT && settings.XonChar == 5);
	CHECK(BuildCommDCBA("96,e,7,2,x", &settings));
	CHECK(settings.BaudRate == 9600 && settings.ByteSize == 7 && settings.Parity == EVENPARITY && settings.StopBits == TWOSTOPBITS && settings.fInX);
	CHECK(BuildCommDCBAndTimeoutsW(L"baud=115200 parity=O data=8 stop=1.5 to=on xon=off octs=on dtr=hs rts=tg", &settings, &timeouts));
	CHECK(settings.BaudRate == 115200 && settings.Parity == ODDPARITY && settings.ByteSize == 8 && settings.StopBits == ONE5STOPBITS);
	CHECK(!settings.fInX && settings.fOutxCtsFlow && settings.fDtrControl == DTR_CONTROL_HANDSHAKE && settings.fRtsControl == RTS_CONTROL_TOGGLE);
	CHECK(timeouts.WriteTotalTimeoutConstant == 60000);
	CHECK(!BuildCommDCBW(L"baud=9600 colour=red", &settings) && GetLastError() == ERROR_INVALID_PARAMETER && settings.BaudRate == 115200);
	CHECK(IsValidLanguageGroup(LGRPID_WESTERN_EUROPE, LGRPID_INSTALLED) && !IsValidLanguageGroup(18, LGRPID_INSTALLED));
	return 0;
}

typedef LONG (WINAPI *verifier)(const WCHAR *name);

static int check_packages(void)
{
	static const WCHAR full[] = L"Contoso.Notes_1.2.3.4_x64__8wekyb3d8bbwe", family[] = L"Contoso.Notes_8wekyb3d8bbwe";
	/* The publisher whose identity every package of Windows itself carries. */
	static WCHAR name[] = L"Contoso.Notes", publisher[] = L"CN=Microsoft Corporation, O=Microsoft Corporation, L=Redmond, S=Washington, C=US";
	PACKAGE_ID id = {.processorArchitecture = PROCESSOR_ARCHITECTURE_AMD64, .name = name, .publisher = publisher};
	WCHAR text[200], other[200];
	BYTE buffer[400];
	UINT32 size = 0, second = ARRAYSIZE(other);
	id.version.Major = 1;
	id.version.Minor = 2;
	id.version.Build = 3;
	id.version.Revision = 4;
	/* By name, since import libraries of the toolchain do not all have them. */
	const HMODULE kernel = LoadLibraryW(L"kernelbase.dll");
	const verifier verify_full = (verifier)(void *)GetProcAddress(kernel, "VerifyPackageFullName");
	const verifier verify_family = (verifier)(void *)GetProcAddress(kernel, "VerifyPackageFamilyName");
	CHECK(verify_full && verify_family);
	CHECK(!verify_full(full) && !verify_family(family) && verify_full(family) == ERROR_INVALID_PARAMETER);
	CHECK(PackageFamilyNameFromFullName(full, &size, NULL) == ERROR_INSUFFICIENT_BUFFER && size == ARRAYSIZE(family));
	CHECK(!PackageFamilyNameFromFullName(full, &size, text) && same(text, family));
	size = ARRAYSIZE(text);
	CHECK(!PackageFullNameFromId(&id, &size, text) && same(text, full) && size == ARRAYSIZE(full));
	size = sizeof buffer;
	CHECK(!PackageIdFromFullName(full, PACKAGE_INFORMATION_BASIC, &size, buffer));
	const PACKAGE_ID *read = (const PACKAGE_ID *)buffer;
	CHECK(read->version.Version == id.version.Version && same(read->name, name) && same(read->publisherId, L"8wekyb3d8bbwe") && !*read->resourceId);
	size = ARRAYSIZE(text);
	CHECK(!FormatApplicationUserModelId(family, L"App", &size, text) && same(text, L"Contoso.Notes_8wekyb3d8bbwe!App"));
	size = ARRAYSIZE(text);
	CHECK(!ParseApplicationUserModelId(L"Contoso.Notes_8wekyb3d8bbwe!App", &size, text, &second, other) && same(text, family) && same(other, L"App"));
	return 0;
}

static void CALLBACK state_changed(BOOLEAN quiesced, void *context) {}

/* A desktop program may ask to hear of its suspension too, through the names the system gives these calls. */
static int check_app_state(void)
{
	const HMODULE library = LoadLibraryW(L"api-ms-win-core-psm-appnotify-l1-1-0.dll");
	ULONG (WINAPI *const add)(void *, void *, void **) = (void *)GetProcAddress(library, "RegisterAppStateChangeNotification");
	void (WINAPI *const remove)(void *) = (void *)GetProcAddress(library, "UnregisterAppStateChangeNotification");
	void *registration = NULL;
	CHECK(add && remove && !add(state_changed, NULL, &registration) && registration);
	remove(registration);
	CHECK(add(NULL, NULL, &registration) == ERROR_INVALID_PARAMETER);
	return 0;
}

int raven_entry(void)
{
	int (*const checks[])(void) = {check_resources, check_streams, check_serial, check_packages, check_app_state};
	const WCHAR *line = GetCommandLineW();
	const int length = lstrlenW(line);
	if (length > 5 && same(line + length - 5, L" copy"))
		return 77;
	for (SIZE_T index = 0; index < ARRAYSIZE(checks); ++index) {
		const int failed = checks[index]();
		if (failed)
			return failed;
	}
	return 0;
}
