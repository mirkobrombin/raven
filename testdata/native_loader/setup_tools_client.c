/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The tools setups run by their command lines, with what they say and the codes they end with, and what a program then finds through the interfaces of
 * the system. The line of the first check that failed is said. */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <ole2.h>
#include <netfw.h>
#include <lzexpand.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

static int checks;
static char said[65536];

/* Runs a command line and gives its exit code; what it wrote is in said. */
static DWORD run(const WCHAR *line)
{
	SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
	STARTUPINFOW about = {sizeof about};
	PROCESS_INFORMATION made;
	HANDLE from, to;
	WCHAR copy[512];
	DWORD size = 0, got, code = 0xffffffff;
	lstrcpyW(copy, line);
	CreatePipe(&from, &to, &inherited, 0);
	SetHandleInformation(from, HANDLE_FLAG_INHERIT, 0);
	about.dwFlags = STARTF_USESTDHANDLES;
	about.hStdOutput = about.hStdError = to;
	if (CreateProcessW(NULL, copy, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &about, &made)) {
		CloseHandle(to);
		while (size < sizeof said - 1 && ReadFile(from, said + size, sizeof said - 1 - size, &got, NULL) && got)
			size += got;
		WaitForSingleObject(made.hProcess, 30000);
		GetExitCodeProcess(made.hProcess, &code);
		CloseHandle(made.hThread);
		CloseHandle(made.hProcess);
	} else {
		CloseHandle(to);
	}
	CloseHandle(from);
	said[size] = 0;
	return code;
}

static BOOL has(const char *text)
{
	const int size = lstrlenA(text);
	const char *at;
	for (at = said; *at; ++at) {
		int index = 0;
		while (index < size && at[index] == text[index])
			++index;
		if (index == size)
			return TRUE;
	}
	return FALSE;
}

static int check_services(void)
{
	run(L"sc.exe delete RavenProbe");
	CHECK(run(L"sc.exe query RavenProbe") == ERROR_SERVICE_DOES_NOT_EXIST && has("1060"));
	CHECK(run(L"sc create RavenProbe binPath= \"C:\\probe\\service.exe -run\" start= demand DisplayName= \"Raven Probe\"") == 0 && has("SUCCESS"));
	CHECK(run(L"sc query RavenProbe") == 0 && has("STOPPED") && has("SERVICE_NAME: RavenProbe"));
	CHECK(run(L"sc qc RavenProbe") == 0 && has("C:\\probe\\service.exe -run") && has("DEMAND_START") && has("Raven Probe"));
	CHECK(run(L"sc config RavenProbe start= disabled") == 0);
	CHECK(run(L"sc qc RavenProbe") == 0 && has("DISABLED"));
	CHECK(run(L"sc delete RavenProbe") == 0);
	CHECK(run(L"net start") == 0);
	CHECK(run(L"net stop RavenProbe") == 2);
	return 0;
}

static int check_access(void)
{
	const HANDLE file = CreateFileW(L"raven-access.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	CHECK(file != INVALID_HANDLE_VALUE);
	CloseHandle(file);
	CHECK(run(L"icacls raven-access.txt /grant *S-1-1-0:(RX)") == 0 && has("Successfully processed 1 files"));
	CHECK(run(L"icacls raven-access.txt") == 0 && has("Everyone:(RX)"));
	CHECK(run(L"icacls raven-access.txt /remove *S-1-1-0") == 0);
	CHECK(run(L"icacls raven-access.txt") == 0 && !has("Everyone:(RX)"));
	CHECK(run(L"icacls raven-missing.txt") == ERROR_FILE_NOT_FOUND);
	CHECK(run(L"cacls raven-access.txt /E /G Everyone:F") == 0);
	CHECK(run(L"cacls raven-access.txt") == 0 && has("Everyone:(F)"));
	DeleteFileW(L"raven-access.txt");
	return 0;
}
