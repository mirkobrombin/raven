#include <windows.h>
#include <tlhelp32.h>

/* Starts itself several times over, one after another and one inside another. Each child finds the parent that started it, the
   environment it was given and its folder, and ends with a code of more than a byte; one ends by an exception and one is ended from
   outside. A child told to hold writes HOLD and waits for a line, while whoever runs the test looks at where it runs. */

static WCHAR program[MAX_PATH];

static void say(const char *text)
{
	DWORD done;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &done, NULL);
}

static DWORD parent_of(DWORD id)
{
	DWORD parent = 0;
	HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	PROCESSENTRY32W entry;
	entry.dwSize = sizeof entry;
	for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
		if (entry.th32ProcessID == id)
			parent = entry.th32ParentProcessID;
	CloseHandle(snapshot);
	return parent;
}

/* Runs this program with a letter for what to do, how deep to go and who starts it; the code it ended with. */
static DWORD run(WCHAR what, WCHAR depth, BOOL end)
{
	WCHAR line[32], number[12], *at = number + 11;
	lstrcpyW(line, L"client X 0 ");
	line[7] = what;
	line[9] = depth;
	*at = 0;
	for (DWORD id = GetCurrentProcessId(); id; id /= 10)
		*--at = (WCHAR)('0' + id % 10);
	lstrcatW(line, at);
	WCHAR step[2] = {depth, 0};
	SetEnvironmentVariableW(L"PREPARED_STEP", step);
	STARTUPINFOW startup;
	PROCESS_INFORMATION process;
	for (unsigned index = 0; index < sizeof startup; index++)
		((volatile char *)&startup)[index] = 0;
	startup.cb = sizeof startup;
	if (!CreateProcessW(program, line, NULL, NULL, TRUE, 0, NULL, L"C:\\Windows", &startup, &process))
		return 1;
	if (end)
		TerminateProcess(process.hProcess, 0x12345);
	DWORD code = 2;
	if (WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0)
		GetExitCodeProcess(process.hProcess, &code);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return code;
}

int raven_entry(void)
{
	GetModuleFileNameW(NULL, program, MAX_PATH);
	const WCHAR *line = GetCommandLineW();
	if (line[0] == 'c' && line[1] == 'l' && line[2] == 'i') {
		const WCHAR what = line[7], depth = line[9];
		DWORD creator = 0;
		for (const WCHAR *digit = line + 11; *digit; digit++)
			creator = creator * 10 + (*digit - '0');
		WCHAR step[4], folder[MAX_PATH];
		GetEnvironmentVariableW(L"PREPARED_STEP", step, 4);
		GetCurrentDirectoryW(MAX_PATH, folder);
		if (parent_of(GetCurrentProcessId()) != creator || step[0] != depth || lstrcmpiW(folder, L"C:\\Windows"))
			ExitProcess(3);
		if (what == 'F')
			*(volatile int *)0 = 0;
		if (what == 'S')
			Sleep(60000);
		if (what == 'H') {
			char byte = 0;
			DWORD got = 0;
			say("HOLD\n");
			while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), &byte, 1, &got, NULL) && got && byte != '\n') {}
		}
		if (what == 'N' && depth > '0' && run('N', depth - 1, FALSE) != 0x10000u + depth - 1)
			ExitProcess(4);
		ExitProcess(0x10000u + depth);
	}
	static const struct { WCHAR what, depth; BOOL end; DWORD code; } steps[] = {{'C', '1', 0, 0x10031}, {'C', '2', 0, 0x10032},
		{'C', '3', 0, 0x10033}, {'C', '4', 0, 0x10034}, {'N', '3', 0, 0x10033}, {'F', '5', 0, EXCEPTION_ACCESS_VIOLATION},
		{'S', '6', 1, 0x12345}, {'P', '8', 0, 0x10038}, {'C', '9', 0, 0x10039}, {'H', '7', 0, 0x10037}};
	BOOL right = TRUE;
	for (unsigned index = 0; index < sizeof steps / sizeof *steps; index++) {
		/* The prepared host waits a second for a start (native-prepared-start.py): this one comes once it ended. */
		if (steps[index].what == 'P')
			Sleep(2500);
		const DWORD code = run(steps[index].what, steps[index].depth, steps[index].end);
		if (code == steps[index].code)
			continue;
		char text[] = "step ? ended with ????????\n";
		text[5] = (char)steps[index].depth;
		for (int digit = 0; digit < 8; digit++)
			text[18 + digit] = "0123456789abcdef"[code >> (28 - 4 * digit) & 15];
		say(text);
		right = FALSE;
	}
	say(right ? "PASS\n" : "FAIL\n");
	ExitProcess(0);
}
