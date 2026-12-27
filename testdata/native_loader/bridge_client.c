/* Host bridges: pipe names that a prefix declares in sandbox.conf, which a Linux helper serves and no program of the prefix can. The harness,
   scripts/native-bridge.py, runs each mode with a pipe name. The result is 0, or the line of the check that failed. */
#define _WIN32_WINNT 0x0602
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <shellapi.h>

NTSTATUS NTAPI NtOpenFile(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG);
NTSTATUS NTAPI NtCreateNamedPipeFile(PHANDLE, ULONG, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG,
	ULONG, PLARGE_INTEGER);

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static const WCHAR *name;
static WCHAR **arguments;
static int argument_count;

static int length_of(const WCHAR *text)
{
	int length = 0;
	while (text[length])
		++length;
	return length;
}

static void append(WCHAR *to, const WCHAR *text)
{
	to += length_of(to);
	while ((*to++ = *text++))
		;
}

static int same(const char *left, const char *right, int length)
{
	for (int index = 0; index < length; ++index)
		if (left[index] != right[index])
			return 0;
	return 1;
}

static void number_text(WCHAR *text, unsigned long long value)
{
	WCHAR digits[24];
	int count = 0;
	do digits[count++] = (WCHAR)(L'0' + value % 10); while (value /= 10);
	while (count)
		*text++ = digits[--count];
	*text = 0;
}

static unsigned long long number_of(const WCHAR *text)
{
	unsigned long long value = 0;
	while (*text >= L'0' && *text <= L'9')
		value = value * 10 + (unsigned long long)(*text++ - L'0');
	return value;
}

static void out(const char *text)
{
	DWORD written;
	int length = 0;
	while (text[length])
		++length;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, (DWORD)length, &written, NULL);
}

// Spelling 0, 1 and 2 are \\.\pipe\, \\?\pipe\ and \??\pipe\. Spelling 3, 4 and 5 are the same with the prefix and the name in mixed case.
static void path_of(WCHAR *path, int spelling)
{
	static const WCHAR *const prefixes[] = {L"\\\\.\\pipe\\", L"\\\\?\\pipe\\", L"\\??\\pipe\\", L"\\\\.\\PIPE\\", L"\\\\?\\Pipe\\", L"\\??\\pIpE\\"};
	path[0] = 0;
	append(path, prefixes[spelling]);
	WCHAR *at = path + length_of(path);
	for (int index = 0; name[index]; ++index)
		at[index] = spelling >= 3 && index % 2 == 0 && name[index] >= L'a' && name[index] <= L'z' ? (WCHAR)(name[index] - 32) : name[index];
	at[length_of(name)] = 0;
}

static void narrow_path_of(char *path, int spelling)
{
	WCHAR wide[128];
	path_of(wide, spelling);
	int index = 0;
	for (; wide[index]; ++index)
		path[index] = (char)wide[index];
	path[index] = 0;
}

// Opens a pipe path by method 0 CreateFileW, 1 CreateFileA, 2 CreateFile2, 3 NtOpenFile, 4 NtCreateFile. The native calls take the
// \??\pipe\ spellings, and *status gets their NTSTATUS.
static HANDLE open_by(int method, int spelling, DWORD flags, NTSTATUS *status)
{
	WCHAR path[128];
	char narrow[128];
	path_of(path, spelling);
	narrow_path_of(narrow, spelling);
	if (method == 0)
		return CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, flags, NULL);
	if (method == 1)
		return CreateFileA(narrow, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, flags, NULL);
	if (method == 2)
		return CreateFile2(path, GENERIC_READ | GENERIC_WRITE, 0, OPEN_EXISTING, NULL);
	UNICODE_STRING text = {(USHORT)(length_of(path) * 2), (USHORT)(length_of(path) * 2 + 2), path};
	OBJECT_ATTRIBUTES attributes = {0};
	attributes.Length = sizeof(attributes);
	attributes.ObjectName = &text;
	attributes.Attributes = OBJ_CASE_INSENSITIVE;
	IO_STATUS_BLOCK block;
	HANDLE handle = INVALID_HANDLE_VALUE;
	*status = method == 3 ? NtOpenFile(&handle, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &attributes, &block, 0, FILE_SYNCHRONOUS_IO_NONALERT) :
		NtCreateFile(&handle, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &attributes, &block, NULL, 0, 0, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
	return *status ? INVALID_HANDLE_VALUE : handle;
}

// Opens the pipe by its native name, or makes a server end of it with a disposition: form 0 is \??\pipe\NAME, 1 is
// \Device\NamedPipe\NAME and 2 is NAME in the directory of pipes.
static NTSTATUS native_pipe(HANDLE *handle, int form, ULONG disposition)
{
	WCHAR path[128];
	UNICODE_STRING text = {0, 0, path};
	OBJECT_ATTRIBUTES attributes = {0};
	IO_STATUS_BLOCK block;
	LARGE_INTEGER timeout;
	HANDLE directory = NULL;
	attributes.Length = sizeof(attributes);
	attributes.ObjectName = &text;
	attributes.Attributes = OBJ_CASE_INSENSITIVE;
	path[0] = 0;
	append(path, form == 0 ? L"\\??\\pipe\\" : L"\\Device\\NamedPipe\\");
	if (form == 2) {
		text.Length = (USHORT)(length_of(path) * 2);
		const NTSTATUS status = NtOpenFile(&directory, GENERIC_READ | SYNCHRONIZE, &attributes, &block, 3, FILE_SYNCHRONOUS_IO_NONALERT);
		if (status)
			return status;
		attributes.RootDirectory = directory;
		path[0] = 0;
	}
	append(path, name);
	text.Length = (USHORT)(length_of(path) * 2);
	timeout.QuadPart = -500000;
	const NTSTATUS status = !disposition ?
		NtOpenFile(handle, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &attributes, &block, 0, FILE_SYNCHRONOUS_IO_NONALERT) :
		NtCreateNamedPipeFile(handle, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &attributes, &block, FILE_SHARE_READ | FILE_SHARE_WRITE, disposition,
			FILE_SYNCHRONOUS_IO_NONALERT, 0, 0, 0, 1, 64, 64, &timeout);
	if (directory)
		CloseHandle(directory);
	return status;
}

// Ten bytes there and back on a byte stream: a read takes what fits its buffer, and the rest comes with the next reads.
static int round_trip(HANDLE pipe)
{
	char reply[10];
	DWORD count, got = 0;
	if (!WriteFile(pipe, "0123456789", 10, &count, NULL) || count != 10)
		return 0;
	if (!ReadFile(pipe, reply, 4, &count, NULL) || !count || count > 4)
		return 0;
	for (got = count; got < 10; got += count)
		if (!ReadFile(pipe, reply + got, 10 - got, &count, NULL) || !count)
			return 0;
	return same(reply, "0123456789", 10);
}

// Runs this program again with `mode`. The exit code, or 1000 + the error when it does not start.
static DWORD run_self(const WCHAR *mode, BOOL inherit, BOOL wait)
{
	static WCHAR self[MAX_PATH], line[MAX_PATH + 256];
	STARTUPINFOW startup = {sizeof(startup)};
	PROCESS_INFORMATION process;
	DWORD code = 0;
	GetModuleFileNameW(NULL, self, MAX_PATH);
	line[0] = 0;
	append(line, L"\"");
	append(line, self);
	append(line, L"\" ");
	append(line, mode);
	if (!CreateProcessW(self, line, NULL, NULL, inherit, 0, NULL, NULL, &startup, &process))
		return 1000 + GetLastError();
	if (wait) {
		WaitForSingleObject(process.hProcess, 60000);
		GetExitCodeProcess(process.hProcess, &code);
	}
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return code;
}

// A mode, the pipe name, then `rest`.
static void mode_line(WCHAR *line, const WCHAR *mode, const WCHAR *rest)
{
	line[0] = 0;
	append(line, mode);
	append(line, L" ");
	append(line, name);
	append(line, L" ");
	append(line, rest);
}

// A declared name that no helper serves. No program of the prefix can serve it either (5). An open, a wait or a call fails with `error`: 2
// without a helper, 5 in a run without a broker.
static int reserved(DWORD error)
{
	const NTSTATUS expected = error == ERROR_ACCESS_DENIED ? (NTSTATUS)0xc0000022L : (NTSTATUS)0xc0000034L;
	char answer[8];
	DWORD count;
	NTSTATUS status = 0;
	for (int spelling = 0; spelling < 6; ++spelling) {
		WCHAR path[128];
		char narrow[128];
		path_of(path, spelling);
		narrow_path_of(narrow, spelling);
		CHECK(CreateNamedPipeW(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 1, 64, 64, 0, NULL) == INVALID_HANDLE_VALUE &&
			GetLastError() == ERROR_ACCESS_DENIED);
		CHECK(CreateNamedPipeA(narrow, PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE, PIPE_UNLIMITED_INSTANCES, 64, 64, 0, NULL) ==
			INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED);
		for (int method = 0; method < 3; ++method)
			CHECK(open_by(method, spelling, 0, &status) == INVALID_HANDLE_VALUE && GetLastError() == error);
		if (spelling == 2 || spelling == 5)
			for (int method = 3; method < 5; ++method)
				CHECK(open_by(method, spelling, 0, &status) == INVALID_HANDLE_VALUE && status == expected);
		CHECK(!WaitNamedPipeW(path, 100) && GetLastError() == error);
		CHECK(!WaitNamedPipeA(narrow, NMPWAIT_USE_DEFAULT_WAIT) && GetLastError() == error);
		CHECK(!CallNamedPipeW(path, "ping", 4, answer, sizeof(answer), &count, 100) && GetLastError() == error);
		CHECK(!CallNamedPipeA(narrow, "ping", 4, answer, sizeof(answer), &count, 100) && GetLastError() == error);
	}
	HANDLE handle;
	for (int form = 0; form < 3; ++form) {
		CHECK(native_pipe(&handle, form, FILE_CREATE) == (NTSTATUS)0xc0000022L);
		CHECK(native_pipe(&handle, form, FILE_OPEN_IF) == (NTSTATUS)0xc0000022L);
		CHECK(native_pipe(&handle, form, 0) == expected);
	}
	return 0;
}

// The name is an ordinary pipe of the prefix: a server here takes clients by every spelling, and by the native calls.
static int ordinary(void)
{
	WCHAR path[128];
	char reply[2];
	DWORD count;
	NTSTATUS status = 0;
	path_of(path, 0);
	for (int spelling = 0; spelling < 6; ++spelling)
		for (int method = 0; method < 5; ++method) {
			if (method >= 3 && spelling != 2 && spelling != 5)
				continue;
			HANDLE server = CreateNamedPipeW(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, PIPE_UNLIMITED_INSTANCES, 64, 64, 0, NULL);
			CHECK(server != INVALID_HANDLE_VALUE);
			CHECK(WaitNamedPipeW(path, 100));
			HANDLE client = open_by(method, spelling, 0, &status);
			CHECK(client != INVALID_HANDLE_VALUE);
			CHECK(WriteFile(client, "hi", 2, &count, NULL) && count == 2);
			CHECK(ReadFile(server, reply, 2, &count, NULL) && count == 2 && same(reply, "hi", 2));
			CloseHandle(client);
			CloseHandle(server);
		}
	for (int form = 0; form < 3; ++form) {
		HANDLE server, client;
		CHECK(!native_pipe(&server, form, FILE_CREATE));
		CHECK(!native_pipe(&client, form, 0));
		CHECK(WriteFile(client, "hi", 2, &count, NULL) && count == 2);
		CHECK(ReadFile(server, reply, 2, &count, NULL) && count == 2 && same(reply, "hi", 2));
		CloseHandle(client);
		CloseHandle(server);
	}
	return 0;
}

// Overlapped transfers complete through their event.
static int overlapped_trip(HANDLE pipe)
{
	OVERLAPPED io = {0};
	char reply[3];
	DWORD count;
	io.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	CHECK(io.hEvent);
	CHECK(WriteFile(pipe, "abc", 3, NULL, &io) || GetLastError() == ERROR_IO_PENDING);
	CHECK(GetOverlappedResult(pipe, &io, &count, TRUE) && count == 3);
	ResetEvent(io.hEvent);
	CHECK(ReadFile(pipe, reply, 3, NULL, &io) || GetLastError() == ERROR_IO_PENDING);
	CHECK(GetOverlappedResult(pipe, &io, &count, TRUE) && count == 3 && same(reply, "abc", 3));
	CloseHandle(io.hEvent);
	return 0;
}

// A bridge with a helper. Each open starts one, by every spelling and call. A wait starts none. The harness counts the starts.
static int routed(void)
{
	WCHAR path[128], line[256], value[24];
	NTSTATUS status = 0;
	path_of(path, 0);
	CHECK(WaitNamedPipeW(path, 1000));
	CHECK(CreateNamedPipeW(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 1, 64, 64, 0, NULL) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED);
	for (int spelling = 0; spelling < 6; ++spelling)
		for (int method = 0; method < 5; ++method) {
			if (method >= 3 && spelling != 2 && spelling != 5)
				continue;
			HANDLE pipe = open_by(method, spelling, 0, &status);
			CHECK(pipe != INVALID_HANDLE_VALUE);
			CHECK(round_trip(pipe));
			CloseHandle(pipe);
		}
	for (int form = 0; form < 3; ++form) {
		HANDLE native;
		CHECK(native_pipe(&native, form, FILE_CREATE) == (NTSTATUS)0xc0000022L);
		CHECK(!native_pipe(&native, form, 0) && round_trip(native));
		CloseHandle(native);
	}
	HANDLE pipe = open_by(0, 4, FILE_FLAG_OVERLAPPED, &status);
	CHECK(pipe != INVALID_HANDLE_VALUE);
	const int failed = overlapped_trip(pipe);
	if (failed)
		return failed;
	CloseHandle(pipe);
	// A child uses the connection it inherits, as with every other pipe, and opens one of its own.
	SECURITY_ATTRIBUTES inherited = {sizeof(inherited), NULL, TRUE};
	pipe = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, &inherited, OPEN_EXISTING, 0, NULL);
	CHECK(pipe != INVALID_HANDLE_VALUE);
	number_text(value, (unsigned long long)(ULONG_PTR)pipe);
	mode_line(line, L"inherited", value);
	CHECK(run_self(line, TRUE, TRUE) == 0);
	CHECK(round_trip(pipe));
	CloseHandle(pipe);
	return 0;
}

static int inherited_child(HANDLE value)
{
	NTSTATUS status = 0;
	CHECK(round_trip(value));
	HANDLE pipe = open_by(0, 0, 0, &status);
	CHECK(pipe != INVALID_HANDLE_VALUE && round_trip(pipe));
	CloseHandle(pipe);
	return 0;
}

// Waits for the process `parent` to end.
static void outlive(DWORD parent)
{
	for (int tries = 0; tries < 400; ++tries) {
		HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, parent);
		if (!process)
			return;
		const DWORD state = WaitForSingleObject(process, 50);
		CloseHandle(process);
		if (state != WAIT_TIMEOUT)
			return;
	}
}

static void note(const char *text)
{
	HANDLE file = CreateFileW(L"C:\\bridge-survive.txt", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
	DWORD written;
	int length = 0;
	while (text[length])
		++length;
	WriteFile(file, text, (DWORD)length, &written, NULL);
	CloseHandle(file);
}

// The launcher starts a child and ends. The child waits for that end, opens the bridge, starts a grandchild and ends. The grandchild does the
// same after the child. Each notes its result in C:\bridge-survive.txt.
static int survive(const WCHAR *stage, DWORD parent)
{
	WCHAR line[256], value[24];
	NTSTATUS status = 0;
	const int child = stage[0] == L'c';
	number_text(value, GetCurrentProcessId());
	if (stage[0] == L'l') {
		mode_line(line, L"survive", L"child ");
		append(line, value);
		CHECK(run_self(line, FALSE, FALSE) == 0);
		return 0;
	}
	outlive(parent);
	HANDLE pipe = open_by(0, child ? 4 : 2, 0, &status);
	const int good = pipe != INVALID_HANDLE_VALUE && round_trip(pipe);
	if (pipe != INVALID_HANDLE_VALUE)
		CloseHandle(pipe);
	note(child ? (good ? "child ok\n" : "child failed\n") : (good ? "grandchild ok\n" : "grandchild failed\n"));
	CHECK(good);
	if (child) {
		mode_line(line, L"survive", L"grandchild ");
		append(line, value);
		CHECK(run_self(line, FALSE, FALSE) == 0);
	}
	return 0;
}

// For a warm start: waits for a line on standard input, then reports what each name is in this run.
static int warm(void)
{
	WCHAR path[128];
	char byte;
	DWORD count;
	NTSTATUS status = 0;
	out("READY\n");
	while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), &byte, 1, &count, NULL) && count == 1 && byte != '\n')
		;
	for (int index = 2; index < argument_count; ++index) {
		name = arguments[index];
		path_of(path, 0);
		HANDLE pipe = CreateNamedPipeW(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 1, 64, 64, 0, NULL);
		if (pipe != INVALID_HANDLE_VALUE)
			out("ORDINARY\n");
		else if ((pipe = open_by(0, 0, 0, &status)) != INVALID_HANDLE_VALUE)
			out(round_trip(pipe) ? "SERVED\n" : "BROKEN\n");
		else
			out("RESERVED\n");
		if (pipe != INVALID_HANDLE_VALUE)
			CloseHandle(pipe);
	}
	return 0;
}

// A server of the prefix for the name, made before the prefix declared it: it must get no client until C:\bridge-serve-stop exists.
static int serve(void)
{
	WCHAR path[128];
	OVERLAPPED io = {0};
	path_of(path, 0);
	HANDLE server = CreateNamedPipeW(path, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE, 1, 64, 64, 0, NULL);
	io.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	CHECK(server != INVALID_HANDLE_VALUE && io.hEvent);
	CHECK(!ConnectNamedPipe(server, &io) && GetLastError() == ERROR_IO_PENDING);
	out("LISTENING\n");
	for (int tries = 0; tries < 1200 && GetFileAttributesW(L"C:\\bridge-serve-stop") == INVALID_FILE_ATTRIBUTES; ++tries)
		CHECK(WaitForSingleObject(io.hEvent, 50) == WAIT_TIMEOUT);
	CHECK(WaitForSingleObject(io.hEvent, 0) == WAIT_TIMEOUT);
	CloseHandle(server);
	return 0;
}

int raven_entry(void)
{
	arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
	if (!arguments || argument_count < 3)
		return 1;
	const WCHAR *mode = arguments[1];
	name = arguments[2];
	// "ordinary NAME..." and "reserved ERROR NAME..." check each name.
	if (mode[0] == L'o' || (mode[0] == L'r' && mode[1] == L'e')) {
		const int first = mode[0] == L'o' ? 2 : 3;
		for (int index = first; index < argument_count; ++index) {
			name = arguments[index];
			const int failed = mode[0] == L'o' ? ordinary() : reserved((DWORD)number_of(arguments[2]));
			if (failed)
				return failed;
		}
		return argument_count > first ? 0 : 4;
	}
	switch (mode[0]) {
	case L'r': return routed();
	case L'i': return argument_count == 4 ? inherited_child((HANDLE)(ULONG_PTR)number_of(arguments[3])) : 5;
	case L's': return mode[1] == L'e' ? serve() : argument_count >= 4 ? survive(arguments[3], argument_count == 5 ? (DWORD)number_of(arguments[4]) : 0) : 6;
	case L'w': return warm();
	}
	return 7;
}
