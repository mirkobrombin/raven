#include <windows.h>

/* Starts itself again, each time to end in another way, and checks the code its parent reads: one of more than a byte, the one of the
   exception that stopped the program, and the one given by whoever ended it. */

static DWORD run(WCHAR what)
{
	WCHAR program[MAX_PATH], line[] = L"child X";
	STARTUPINFOW startup;
	PROCESS_INFORMATION process;
	DWORD code = 2;
	line[6] = what;
	for (unsigned index = 0; index < sizeof startup; index++)
		((volatile char *)&startup)[index] = 0;
	startup.cb = sizeof startup;
	GetModuleFileNameW(NULL, program, MAX_PATH);
	if (!CreateProcessW(program, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
		return 1;
	if (what == 'S')
		TerminateProcess(process.hProcess, 0x12345);
	if (WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0)
		GetExitCodeProcess(process.hProcess, &code);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return code;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW();
	if (line[0] == 'c' && line[1] == 'h' && line[2] == 'i') {
		if (line[6] == 'F')
			*(volatile int *)0 = 0;
		if (line[6] == 'I')
			__asm__ volatile("ud2");
		if (line[6] == 'S')
			Sleep(60000);
		ExitProcess(0x10031);
	}
	if (run('C') != 0x10031)
		return 11;
	if (run('F') != (DWORD)EXCEPTION_ACCESS_VIOLATION)
		return 12;
	if (run('I') != (DWORD)EXCEPTION_ILLEGAL_INSTRUCTION)
		return 13;
	return run('S') == 0x12345 ? 0 : 14;
}
