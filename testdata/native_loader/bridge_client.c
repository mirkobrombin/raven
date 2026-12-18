/* Host bridges: pipe names that a prefix declares in sandbox.conf, served by a host helper and by no program of the prefix. The harness,
   scripts/native-bridge.py, runs each mode with a pipe name; the result is 0, or the line of the check that failed. */
#define _WIN32_WINNT 0x0602
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <shellapi.h>

NTSTATUS NTAPI NtOpenFile(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG);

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

// Spelling 0, 1 and 2 are \\.\pipe\, \\?\pipe\ and \??\pipe\; 3, 4 and 5 are the same with the prefix and the name in mixed case.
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

// Opens a pipe path by method 0 CreateFileW, 1 CreateFileA, 2 CreateFile2, 3 NtOpenFile, 4 NtCreateFile; the native calls take the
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

// The helper starts the log of the prefix's drive_c holds a line for.
static int helper_starts(void)
{
	static char text[65536];
	HANDLE log = CreateFileW(L"C:\\bridge-helper.log", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	DWORD count = 0;
	int lines = 0;
	if (log == INVALID_HANDLE_VALUE)
		return 0;
	ReadFile(log, text, sizeof(text), &count, NULL);
	CloseHandle(log);
	for (DWORD index = 0; index < count; ++index)
		lines += text[index] == '\n';
	return lines;
}

// Waits up to five seconds for the log to hold `wanted` starts; a helper writes its line once it runs.
static int helper_starts_reach(int wanted)
{
	for (int tries = 0; tries < 250 && helper_starts() < wanted; ++tries)
		Sleep(20);
	return helper_starts() == wanted;
}

// Runs this program again with `mode`; its exit code, or 1000 + the error when it does not start.
static DWORD run_self(const WCHAR *mode, BOOL inherit, STARTUPINFOW *startup, DWORD flags, BOOL wait)
{
	static WCHAR self[MAX_PATH], line[MAX_PATH + 256];
	STARTUPINFOW plain = {sizeof(plain)};
	PROCESS_INFORMATION process;
	DWORD code = 0;
	GetModuleFileNameW(NULL, self, MAX_PATH);
	line[0] = 0;
	append(line, L"\"");
	append(line, self);
	append(line, L"\" ");
	append(line, mode);
	if (!CreateProcessW(self, line, NULL, NULL, inherit, flags, NULL, NULL, startup ? startup : &plain, &process))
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

// Every call a declared name without a route answers: a server of the prefix is refused (5), and an open, a wait or a call fails with
// `error`, 2 when no helper serves the name and 5 when this launch has no broker that opens bridges.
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
	return 0;
}

// The name is a bridge with a helper: every spelling and open reaches a new helper, waits and calls start none, and the connection
// stays in this process.
static int routed(void)
{
	WCHAR path[128], line[256], value[24];
	char narrow[128], answer[8];
	DWORD count;
	NTSTATUS status = 0;
	path_of(path, 0);
	narrow_path_of(narrow, 3);
	const int before = helper_starts();
	CHECK(WaitNamedPipeW(path, 1000));
	CHECK(WaitNamedPipeA(narrow, NMPWAIT_USE_DEFAULT_WAIT));
	CHECK(!CallNamedPipeW(path, "ping", 4, answer, sizeof(answer), &count, 100) && GetLastError() == ERROR_INVALID_PARAMETER);
	CHECK(!CallNamedPipeA(narrow, "ping", 4, answer, sizeof(answer), &count, 100) && GetLastError() == ERROR_INVALID_PARAMETER);
	CHECK(CreateNamedPipeW(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 1, 64, 64, 0, NULL) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED);
	CHECK(CreateNamedPipeA(narrow, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 1, 64, 64, 0, NULL) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED);
	CHECK(helper_starts() == before);
	int opened = 0;
	for (int spelling = 0; spelling < 6; ++spelling)
		for (int method = 0; method < 5; ++method) {
			if (method >= 3 && spelling != 2 && spelling != 5)
				continue;
			HANDLE pipe = open_by(method, spelling, 0, &status);
			CHECK(pipe != INVALID_HANDLE_VALUE);
			CHECK(round_trip(pipe));
			CloseHandle(pipe);
			++opened;
		}
	// An overlapped handle: the transfer completes through its event.
	HANDLE pipe = open_by(0, 4, FILE_FLAG_OVERLAPPED, &status);
	OVERLAPPED io = {0};
	char reply[3];
	io.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	CHECK(pipe != INVALID_HANDLE_VALUE && io.hEvent);
	CHECK(WriteFile(pipe, "abc", 3, NULL, &io) || GetLastError() == ERROR_IO_PENDING);
	CHECK(GetOverlappedResult(pipe, &io, &count, TRUE) && count == 3);
	ResetEvent(io.hEvent);
	CHECK(ReadFile(pipe, reply, 3, NULL, &io) || GetLastError() == ERROR_IO_PENDING);
	CHECK(GetOverlappedResult(pipe, &io, &count, TRUE) && count == 3 && same(reply, "abc", 3));
	CloseHandle(pipe);
	CloseHandle(io.hEvent);
	++opened;
	CHECK(helper_starts_reach(before + opened));
	// A launch runs at most 32 helpers: the next open is busy, a wait times out until one ends, and then the open works. The helpers of
	// the opens above end first, as the broker counts a helper until it ends.
	static HANDLE held[33];
	Sleep(1500);
	for (int index = 0; index < 32; ++index)
		CHECK((held[index] = open_by(0, index % 6, 0, &status)) != INVALID_HANDLE_VALUE);
	CHECK(open_by(0, 0, 0, &status) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY);
	// A child's linked broker is forked from the broker that runs these helpers, and its end leaves them counted. It ends as soon as
	// the child does; the guest cannot see when, so the check waits a little.
	CHECK(run_self(L"end", FALSE, NULL, 0, TRUE) == 0);
	Sleep(500);
	CHECK(open_by(0, 0, 0, &status) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY);
	CHECK(!WaitNamedPipeW(path, 200) && GetLastError() == ERROR_SEM_TIMEOUT);
	CloseHandle(held[0]);
	CHECK(WaitNamedPipeW(path, 5000));
	CHECK((held[0] = open_by(2, 1, 0, &status)) != INVALID_HANDLE_VALUE && round_trip(held[0]));
	for (int index = 0; index < 32; ++index)
		CloseHandle(held[index]);
	opened += 33;
	CHECK(helper_starts_reach(before + opened));

	// The connection stays in this process: a copy here works, and no other process gets one, by duplication either way, by an inherited
	// handle list or as a standard handle.
	SECURITY_ATTRIBUTES inherited = {sizeof(inherited), NULL, TRUE};
	HANDLE bridge = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, &inherited, OPEN_EXISTING, 0, NULL), copy = NULL;
	CHECK(bridge != INVALID_HANDLE_VALUE);
	CHECK(DuplicateHandle(GetCurrentProcess(), bridge, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS));
	CHECK(round_trip(copy));
	CloseHandle(copy);
	STARTUPINFOW startup = {sizeof(startup)};
	PROCESS_INFORMATION process;
	static WCHAR self[MAX_PATH], idle[MAX_PATH + 16];
	GetModuleFileNameW(NULL, self, MAX_PATH);
	idle[0] = 0;
	append(idle, L"\"");
	append(idle, self);
	append(idle, L"\" idle");
	CHECK(CreateProcessW(self, idle, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process));
	CHECK(!DuplicateHandle(GetCurrentProcess(), bridge, process.hProcess, &copy, 0, FALSE, DUPLICATE_SAME_ACCESS));
	TerminateProcess(process.hProcess, 0);
	WaitForSingleObject(process.hProcess, 10000);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	number_text(value, GetCurrentProcessId());
	line[0] = 0;
	append(line, L"fetch ");
	append(line, value);
	append(line, L" ");
	number_text(value, (unsigned long long)(ULONG_PTR)bridge);
	append(line, value);
	CHECK(run_self(line, FALSE, NULL, 0, TRUE) == 0);
	startup.dwFlags = STARTF_USESTDHANDLES;
	startup.hStdInput = bridge;
	startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
	startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	CHECK(run_self(L"idle", TRUE, &startup, 0, FALSE) == 1000 + ERROR_ACCESS_DENIED);
	SIZE_T size = 0;
	InitializeProcThreadAttributeList(NULL, 1, 0, &size);
	static char list_memory[256];
	STARTUPINFOEXW extended = {{sizeof(extended)}};
	extended.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)list_memory;
	CHECK(size <= sizeof(list_memory) && InitializeProcThreadAttributeList(extended.lpAttributeList, 1, 0, &size));
	CHECK(UpdateProcThreadAttribute(extended.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &bridge, sizeof(bridge), NULL, NULL));
	CHECK(run_self(L"idle", TRUE, &extended.StartupInfo, EXTENDED_STARTUPINFO_PRESENT, FALSE) == 1000 + ERROR_ACCESS_DENIED);
	DeleteProcThreadAttributeList(extended.lpAttributeList);
	// A child that inherits every inheritable handle starts, without this one; it opens the bridge itself, through its own broker channel.
	line[0] = 0;
	append(line, L"inherited ");
	append(line, name);
	append(line, L" ");
	append(line, value);
	CHECK(run_self(line, TRUE, NULL, 0, TRUE) == 0);
	CHECK(round_trip(bridge));
	CloseHandle(bridge);
	return 0;
}

// A child of routed(): the bridge handle value it was not given names no pipe here, and a fresh open works.
static int inherited_child(HANDLE value)
{
	DWORD type;
	NTSTATUS status = 0;
	CHECK(!GetNamedPipeInfo(value, &type, NULL, NULL, NULL));
	HANDLE pipe = open_by(0, 0, 0, &status);
	CHECK(pipe != INVALID_HANDLE_VALUE && round_trip(pipe));
	CloseHandle(pipe);
	return 0;
}

// Asks the process `owner` for its bridge handle, which it may not hand over.
static int fetch(DWORD owner, HANDLE value)
{
	HANDLE process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, owner), copy = NULL;
	CHECK(process);
	CHECK(!DuplicateHandle(process, value, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS));
	CloseHandle(process);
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

// The launcher starts a child and ends; the child waits until it has ended, opens the bridge, starts a grandchild and ends; the grandchild
// does the same after the child. Each notes its result in C:\bridge-survive.txt.
static int survive(const WCHAR *stage, DWORD parent)
{
	WCHAR line[256], value[24];
	NTSTATUS status = 0;
	const int child = stage[0] == L'c';
	number_text(value, GetCurrentProcessId());
	if (stage[0] == L'l') {
		mode_line(line, L"survive", L"child ");
		append(line, value);
		CHECK(run_self(line, FALSE, NULL, 0, FALSE) == 0);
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
		CHECK(run_self(line, FALSE, NULL, 0, FALSE) == 0);
	}
	return 0;
}

// For a warm start: waits for a line on standard input, then reports what the name is in this launch.
static int warm(void)
{
	WCHAR path[128];
	char byte;
	DWORD count;
	NTSTATUS status = 0;
	out("READY\n");
	while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), &byte, 1, &count, NULL) && count == 1 && byte != '\n')
		;
	path_of(path, 0);
	HANDLE server = CreateNamedPipeW(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 1, 64, 64, 0, NULL);
	if (server != INVALID_HANDLE_VALUE) {
		CloseHandle(server);
		out("ORDINARY\n");
		return 0;
	}
	CHECK(GetLastError() == ERROR_ACCESS_DENIED);
	HANDLE pipe = open_by(0, 0, 0, &status);
	const int good = pipe != INVALID_HANDLE_VALUE && round_trip(pipe);
	if (pipe != INVALID_HANDLE_VALUE)
		CloseHandle(pipe);
	out(good ? "ROUTED\n" : "RESERVED\n");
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
	if (!arguments || argument_count < 2)
		return 1;
	const WCHAR *mode = arguments[1];
	if (mode[0] == L'i' && mode[1] == L'd') {
		Sleep(60000);
		return 0;
	}
	if (mode[0] == L'e')
		return 0;
	if (mode[0] == L'f')
		return argument_count == 4 ? fetch((DWORD)number_of(arguments[2]), (HANDLE)(ULONG_PTR)number_of(arguments[3])) : 2;
	if (argument_count < 3)
		return 3;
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
