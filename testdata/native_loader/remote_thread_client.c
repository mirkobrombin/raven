#include <windows.h>

// The SKSE loader's sequence: start a program suspended, write a path and a stub into it, run the stub in a remote thread that loads the
// library and calls its first export, wait for that thread, then let the program's main thread run.
__declspec(dllimport) int dep_value(void);

struct injection {
	ULONG_PTR load_library, get_proc_address;
	char path[MAX_PATH];
	BYTE code[64];
};

// rcx = the block: LoadLibraryA(path), GetProcAddress(library, 1), then the export; the thread returns what it returns.
static const BYTE stub[] = {
	0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0x48, 0x8d, 0x4b, 0x10, 0xff, 0x13, 0x48, 0x8b, 0xc8, 0xba, 0x01, 0x00, 0x00, 0x00,
	0xff, 0x53, 0x08, 0xff, 0xd0, 0x48, 0x83, 0xc4, 0x20, 0x5b, 0xc3,
};

static struct injection block;

// A thread routine that sleeps for the milliseconds of its parameter.
static LPTHREAD_START_ROUTINE sleeper(void)
{
	return (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleA("kernel32.dll"), "Sleep");
}

static int child(DWORD parent)
{
	if (!GetModuleHandleA("remote-thread-payload.dll"))
		return 21;
	if (dep_value() != 42)
		return 22;
	// A thread in the parent, which is not a child of this process: only the parent can end the wait without a time-out, which is no
	// deadlock. It sleeps, so the wait starts before it ends.
	HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
		PROCESS_VM_READ, FALSE, parent);
	HANDLE thread = process ? CreateRemoteThread(process, NULL, 0, sleeper(), (void *)2500, 0, NULL) : NULL;
	if (!thread || WaitForSingleObject(thread, INFINITE) != WAIT_OBJECT_0)
		return 23;
	CloseHandle(thread);
	CloseHandle(process);
	return 0;
}

// A child that inherited a thread handle: it sets the event when one is named, waits for the thread, and checks its exit code and ID.
static int waiter(HANDLE thread, DWORD id, DWORD expected, HANDLE event)
{
	DWORD code = 0;
	if (event && !SetEvent(event))
		return 4;
	if (WaitForSingleObject(thread, 60000) != WAIT_OBJECT_0)
		return 1;
	if (!GetExitCodeThread(thread, &code) || code != expected)
		return 2;
	return GetThreadId(thread) == id ? 0 : 3;
}

static ULONG_PTR number(const char **at)
{
	ULONG_PTR value = 0;
	for (; **at == ' '; ++*at) {}
	for (; **at >= '0' && **at <= '9'; ++*at) value = value * 10 + (ULONG_PTR)(**at - '0');
	return value;
}

// `"<self>" --<mode>` and the numbers.
static void command_line(WCHAR *command, const WCHAR *self, char mode, const ULONG_PTR *numbers, int count)
{
	DWORD used = 0;
	command[used++] = '"';
	for (; *self; ++self) command[used++] = *self;
	for (const char *rest = "\" --"; *rest; ++rest) command[used++] = *rest;
	command[used++] = mode;
	for (int index = 0; index < count; ++index) {
		char digits[20];
		int length = 0;
		for (ULONG_PTR value = numbers[index]; value || !length; value /= 10) digits[length++] = (char)('0' + value % 10);
		command[used++] = ' ';
		while (length) command[used++] = digits[--length];
	}
	command[used] = 0;
}

// Runs a waiter that inherits this process's handles: 0 when it passed, `check` when it did not start, else check * 10 + its code.
static int inherited_wait(const WCHAR *self, HANDLE thread, DWORD id, DWORD expected, HANDLE event, int check)
{
	WCHAR command[MAX_PATH + 96];
	const ULONG_PTR numbers[] = {(ULONG_PTR)thread, id, expected, (ULONG_PTR)event};
	command_line(command, self, 'w', numbers, 4);
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION started;
	DWORD code = 9;
	if (!CreateProcessW(self, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &started))
		return check;
	if (WaitForSingleObject(started.hProcess, 60000) != WAIT_OBJECT_0 || !GetExitCodeProcess(started.hProcess, &code))
		TerminateProcess(started.hProcess, 9);
	CloseHandle(started.hThread);
	CloseHandle(started.hProcess);
	return code ? check * 10 + (int)code : 0;
}

static DWORD WINAPI held(void *event)
{
	return WaitForSingleObject(event, INFINITE) == WAIT_OBJECT_0 ? 0x7e57 : 1;
}

// CreateRemoteThread on the own process makes the thread as CreateThread does, with an inheritable handle. The thread waits for the
// event the child sets, so it ends while the child holds its handle.
static int own_thread_inherited(const WCHAR *self)
{
	SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
	HANDLE event = CreateEventW(&inherit, TRUE, FALSE, NULL);
	DWORD id = 0;
#ifdef _WIN64
	HANDLE thread = event ? CreateRemoteThread(GetCurrentProcess(), &inherit, 0, held, event, 0, &id) : NULL;
#else
	HANDLE thread = event ? CreateThread(&inherit, 0, held, event, 0, &id) : NULL;
#endif
	const int result = thread ? inherited_wait(self, thread, id, 0x7e57, event, 17) : 17;
	if (thread)
		CloseHandle(thread);
	if (event)
		CloseHandle(event);
	return result;
}

int raven_entry(void)
{
	const char *line = GetCommandLineA();
	for (const char *at = line; *at; ++at)
		if (at[0] == '-' && at[1] == '-' && (at[2] == 'c' || at[2] == 'w')) {
			const char mode = at[2];
			at += 3;
			if (mode == 'c')
				return child((DWORD)number(&at));
			const ULONG_PTR thread = number(&at), id = number(&at), code = number(&at);
			return waiter((HANDLE)thread, (DWORD)id, (DWORD)code, (HANDLE)number(&at));
		}
	WCHAR self[MAX_PATH], command[MAX_PATH + 96];
	DWORD length = GetModuleFileNameW(NULL, self, MAX_PATH), index;
	if (!length || length >= MAX_PATH - 1)
		return 1;
#ifndef _WIN64
	/* The 32-bit build checks only its own thread's handle in a child: a remote thread needs a 64-bit caller and target. */
	return own_thread_inherited(self);
#endif
	const ULONG_PTR pid = GetCurrentProcessId();
	command_line(command, self, 'c', &pid, 1);
	length = GetModuleFileNameA(NULL, block.path, MAX_PATH);
	while (length && block.path[length - 1] != '\\') --length;
	for (const char *name = "remote-thread-payload.dll"; *name; ++name) block.path[length++] = *name;
	block.path[length] = 0;
	for (index = 0; index < sizeof stub; ++index) block.code[index] = stub[index];
	HMODULE kernel = GetModuleHandleA("kernel32.dll");
	block.load_library = (ULONG_PTR)GetProcAddress(kernel, "LoadLibraryA");
	block.get_proc_address = (ULONG_PTR)GetProcAddress(kernel, "GetProcAddress");

	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION started;
	if (!CreateProcessW(self, command, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &startup, &started))
		return 2;
	int result = 0;
	HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
		PROCESS_VM_READ, FALSE, started.dwProcessId);
	struct injection *remote = process ? VirtualAllocEx(process, NULL, 8192, MEM_COMMIT, PAGE_EXECUTE_READWRITE) : NULL;
	SIZE_T written = 0;
	DWORD code = 0, thread_id = 0;
	HANDLE weak = NULL, weak_self = NULL;
	if (!process)
		result = 3;
	else if (!remote)
		result = 4;
	else if (!WriteProcessMemory(process, remote, &block, sizeof block, &written) || written != sizeof block)
		result = 5;
	/* No process, or a handle without PROCESS_CREATE_THREAD, starts nothing. */
	else if (CreateRemoteThread(NULL, NULL, 0, (LPTHREAD_START_ROUTINE)remote->code, remote, 0, NULL) || GetLastError() != ERROR_INVALID_HANDLE)
		result = 12;
	else if ((weak = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, started.dwProcessId)) == NULL ||
		CreateRemoteThread(weak, NULL, 0, (LPTHREAD_START_ROUTINE)remote->code, remote, 0, NULL) || GetLastError() != ERROR_ACCESS_DENIED)
		result = 13;
	/* A real handle to this process needs PROCESS_CREATE_THREAD too. */
	else if ((weak_self = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, GetCurrentProcessId())) == NULL ||
		CreateRemoteThread(weak_self, NULL, 0, sleeper(), NULL, 0, NULL) || GetLastError() != ERROR_ACCESS_DENIED)
		result = 14;
	else {
		SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
		HANDLE thread = CreateRemoteThread(process, &inherit, 0, (LPTHREAD_START_ROUTINE)remote->code, remote, 0, &thread_id);
		if (!thread)
			result = 6;
		else if (!thread_id || GetThreadId(thread) != thread_id)
			result = 15;
		/* A child that inherits the handle waits for the thread and reads its exit code first; this process still reads it after. */
		else if (!(result = inherited_wait(self, thread, thread_id, 0x5e5e, NULL, 16))) {
			if (WaitForSingleObject(thread, 60000) != WAIT_OBJECT_0)
				result = 7;
			else if (!GetExitCodeThread(thread, &code) || code != 0x5e5e)
				result = code < 10 ? 70 + (int)code : 8;
		}
		if (thread)
			CloseHandle(thread);
	}
	if (!result)
		result = own_thread_inherited(self);
	if (!result && !VirtualFreeEx(process, remote, 0, MEM_RELEASE))
		result = 9;
	if (!result && ResumeThread(started.hThread) != 1)
		result = 10;
	if (!result && (WaitForSingleObject(started.hProcess, 30000) != WAIT_OBJECT_0 || !GetExitCodeProcess(started.hProcess, &code)))
		result = 11;
	else if (!result && code)
		result = 100 + (int)code;
	if (result)
		TerminateProcess(started.hProcess, 99);
	if (process)
		CloseHandle(process);
	if (weak)
		CloseHandle(weak);
	if (weak_self)
		CloseHandle(weak_self);
	CloseHandle(started.hThread);
	CloseHandle(started.hProcess);
	return result;
}
