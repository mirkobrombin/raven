/* Pipes by the native API, the way Rust's standard library makes the pipes of a child process: a server end without a name in the directory
 * of pipes and a client opened relative to it. Then a named one, the state of a pipe's handles and the version check's narrow form. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef LONG NTSTATUS;
typedef struct {
	USHORT Length, MaximumLength;
	const WCHAR *Buffer;
} UNICODE_STRING;
typedef struct {
	ULONG Length;
	HANDLE RootDirectory;
	UNICODE_STRING *ObjectName;
	ULONG Attributes;
	void *SecurityDescriptor, *SecurityQualityOfService;
} OBJECT_ATTRIBUTES;
typedef struct {
	ULONG_PTR Status, Information;
} IO_STATUS_BLOCK;

typedef NTSTATUS (NTAPI *open_file)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *, ULONG, ULONG);
typedef NTSTATUS (NTAPI *create_pipe)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG,
	ULONG, ULONG, LARGE_INTEGER *);

#define SYNCHRONOUS 0x20
#define NAMED(text) {sizeof text - sizeof(WCHAR), sizeof text, text}

static int carries(HANDLE from, HANDLE to)
{
	char buffer[8] = {0};
	DWORD count = 0;
	return WriteFile(from, "pipe", 4, &count, NULL) && count == 4 && ReadFile(to, buffer, sizeof buffer, &count, NULL) && count == 4 && buffer[0] == 'p' &&
		buffer[3] == 'e';
}

int raven_entry(void)
{
	const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	const open_file open = (open_file)GetProcAddress(ntdll, "NtOpenFile");
	const create_pipe create = (create_pipe)GetProcAddress(ntdll, "NtCreateNamedPipeFile");
	UNICODE_STRING folder = NAMED(L"\\Device\\NamedPipe\\"), empty = {0}, named = NAMED(L"\\??\\pipe\\raven-native-pipe");
	OBJECT_ATTRIBUTES attributes = {sizeof attributes, NULL, &folder};
	IO_STATUS_BLOCK status;
	LARGE_INTEGER timeout = {.QuadPart = -500000};
	HANDLE directory, servers[2], clients[2];
	DWORD mode = 9, instances = 0, flags;
	char user[64], own[64];
	DWORD size = sizeof own;
	OSVERSIONINFOEXA version = {sizeof version, 6, 1};
	if (!open || !create)
		return 1;
	if (open(&directory, SYNCHRONIZE | GENERIC_READ, &attributes, &status, 3, SYNCHRONOUS))
		return 2;
	/* Two of them, which do not lead to each other. */
	for (int index = 0; index < 2; ++index) {
		attributes = (OBJECT_ATTRIBUTES){sizeof attributes, directory, &empty};
		if (create(&servers[index], SYNCHRONIZE | GENERIC_READ, &attributes, &status, FILE_SHARE_WRITE, 2, SYNCHRONOUS, 0, 0, 0, 1, 4096, 4096, &timeout))
			return 3;
		attributes = (OBJECT_ATTRIBUTES){sizeof attributes, servers[index], &empty, 2};
		if (open(&clients[index], SYNCHRONIZE | GENERIC_WRITE | FILE_READ_ATTRIBUTES, &attributes, &status, FILE_SHARE_READ, 0x40 | SYNCHRONOUS))
			return 4;
	}
	if (!carries(clients[1], servers[1]) || !carries(clients[0], servers[0]))
		return 5;
	/* OBJ_INHERIT. */
	if (!GetHandleInformation(clients[0], &flags) || !(flags & HANDLE_FLAG_INHERIT) || !GetHandleInformation(servers[0], &flags) || (flags & HANDLE_FLAG_INHERIT))
		return 6;
	CloseHandle(clients[0]);
	if (ReadFile(servers[0], user, 1, &size, NULL) || GetLastError() != ERROR_BROKEN_PIPE)
		return 7;
	/* A name of the program's own, which the Win32 calls find. */
	attributes = (OBJECT_ATTRIBUTES){sizeof attributes, NULL, &named, 0x40};
	if (create(&servers[0], SYNCHRONIZE | GENERIC_READ | GENERIC_WRITE, &attributes, &status, 3, 1, SYNCHRONOUS, 1, 1, 0, 2, 4096, 4096, &timeout) != (NTSTATUS)0xc0000034)
		return 8;
	if (create(&servers[0], SYNCHRONIZE | GENERIC_READ | GENERIC_WRITE, &attributes, &status, 3, 3, SYNCHRONOUS, 1, 1, 0, 2, 4096, 4096, &timeout) ||
		status.Information != 2)
		return 9;
	clients[0] = CreateFileW(L"\\\\.\\pipe\\raven-native-pipe", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (clients[0] == INVALID_HANDLE_VALUE || !carries(clients[0], servers[0]))
		return 10;
	size = sizeof own;
	if (!GetNamedPipeHandleStateA(servers[0], &mode, &instances, NULL, NULL, user, sizeof user) || mode != PIPE_READMODE_MESSAGE || instances != 1 ||
		!GetUserNameA(own, &size) || lstrcmpA(user, own))
		return 11;
	if (GetNamedPipeHandleStateW(servers[0], NULL, NULL, NULL, NULL, (WCHAR *)user, 1) || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
		return 12;
	if (!VerifyVersionInfoA(&version, VER_MAJORVERSION, VerSetConditionMask(0, VER_MAJORVERSION, VER_GREATER_EQUAL)))
		return 13;
	version.dwMajorVersion = 99;
	return VerifyVersionInfoA(&version, VER_MAJORVERSION, VerSetConditionMask(0, VER_MAJORVERSION, VER_GREATER_EQUAL)) ? 14 : 0;
}
