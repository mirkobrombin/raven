#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* The name of a pipe asked of its handle, by GetFileInformationByHandleEx and NtQueryInformationFile: "\name", what follows \\.\pipe,
   for a server end before, during and after a client, and for the client. Crashpad's crash handler inherits the first instance of its
   pipe from the program it watches, before any client, and learns from the handle which pipe to make more instances of; the child here
   does the same. A code that is not zero names the check that failed; the child's are above 40. */

typedef LONG NTSTATUS;
typedef struct {
	ULONG_PTR Status, Information;
} IO_STATUS_BLOCK;
typedef NTSTATUS (NTAPI *query_file)(HANDLE, IO_STATUS_BLOCK *, void *, ULONG, ULONG);

#define FILE_NAME_INFORMATION_CLASS 9
#define PIPE L"\\\\.\\pipe"
#define NAME L"\\raven-pipe-handle-name"

static union {
	FILE_NAME_INFO info;
	BYTE bytes[sizeof(FILE_NAME_INFO) + MAX_PATH * sizeof(WCHAR)];
} answer;

static void clear(void)
{
	for (unsigned index = 0; index < sizeof answer; ++index)
		((volatile BYTE *)&answer)[index] = 0xcc;
}

static int named(void)
{
	const DWORD length = sizeof NAME - sizeof(WCHAR);
	if (answer.info.FileNameLength != length)
		return 0;
	for (DWORD index = 0; index < length / sizeof(WCHAR); ++index)
		if (answer.info.FileName[index] != NAME[index])
			return 0;
	return 1;
}

/* Whether both calls name the pipe. */
static int knows(HANDLE pipe)
{
	const query_file query = (query_file)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationFile");
	IO_STATUS_BLOCK status;
	clear();
	if (!GetFileInformationByHandleEx(pipe, FileNameInfo, &answer, sizeof answer) || !named())
		return 0;
	clear();
	return query && !query(pipe, &status, &answer, sizeof answer, FILE_NAME_INFORMATION_CLASS) && named();
}

static int child(HANDLE inherited)
{
	WCHAR path[MAX_PATH] = PIPE;
	if (!knows(inherited))
		return 41;
	answer.info.FileName[answer.info.FileNameLength / sizeof(WCHAR)] = 0;
	lstrcatW(path, answer.info.FileName);
	HANDLE second = CreateNamedPipeW(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, 2, 512, 512, 0, NULL);
	if (second == INVALID_HANDLE_VALUE)
		return 42;
	if (!knows(second))
		return 43;
	return 0;
}

int raven_entry(void)
{
	const WCHAR *words = GetCommandLineW();
	while (*words && *words != L'#')
		++words;
	if (*words) {
		ULONG_PTR value = 0;
		while (*++words >= L'0' && *words <= L'9')
			value = value * 10 + (*words - L'0');
		return child((HANDLE)value);
	}

	SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
	HANDLE server = CreateNamedPipeW(PIPE NAME, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
		PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, 2, 512, 512, 0, &inherit);
	if (server == INVALID_HANDLE_VALUE)
		return 1;
	if (!knows(server))
		return 2;

	/* A buffer that ends inside the name gets the whole length and what fits. */
	clear();
	SetLastError(0);
	if (GetFileInformationByHandleEx(server, FileNameInfo, &answer, sizeof(DWORD) + 3 * sizeof(WCHAR)) || GetLastError() != ERROR_MORE_DATA)
		return 3;
	if (answer.info.FileNameLength != sizeof NAME - sizeof(WCHAR) || answer.info.FileName[0] != L'\\' || answer.info.FileName[2] != L'a' ||
		answer.info.FileName[3] != 0xcccc)
		return 4;

	WCHAR command[MAX_PATH + 32] = L"\"", digits[24];
	int at = 23;
	ULONG_PTR value = (ULONG_PTR)server;
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION started;
	DWORD code = 40;
	digits[at] = 0;
	do digits[--at] = (WCHAR)(L'0' + value % 10); while (value /= 10);
	GetModuleFileNameW(NULL, command + 1, MAX_PATH);
	lstrcatW(command, L"\" #");
	lstrcatW(command, digits + at);
	if (!CreateProcessW(NULL, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &started))
		return 5;
	if (WaitForSingleObject(started.hProcess, 20000) != WAIT_OBJECT_0 || !GetExitCodeProcess(started.hProcess, &code))
		return 6;
	if (code)
		return (int)code;

	HANDLE client = CreateFileW(PIPE NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (client == INVALID_HANDLE_VALUE)
		return 7;
	if (!knows(client))
		return 8;
	if (ConnectNamedPipe(server, NULL) || GetLastError() != ERROR_PIPE_CONNECTED)
		return 9;
	if (!knows(server))
		return 10;
	if (!DisconnectNamedPipe(server) || !knows(server))
		return 11;

	/* A handle that is closed has no name. */
	CloseHandle(client);
	SetLastError(0);
	if (GetFileInformationByHandleEx(client, FileNameInfo, &answer, sizeof answer) || GetLastError() != ERROR_INVALID_HANDLE)
		return 12;
	return 0;
}
