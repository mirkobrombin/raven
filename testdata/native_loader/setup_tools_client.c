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

static int check_firewall(void)
{
	const BSTR name = SysAllocString(L"Raven Probe Rule"), program = SysAllocString(L"C:\\probe\\server.exe");
	INetFwPolicy2 *policy;
	INetFwRules *rules;
	INetFwRule *rule;
	INetFwMgr *manager;
	INetFwPolicy *local;
	INetFwProfile *profile;
	INetFwAuthorizedApplications *programs;
	INetFwAuthorizedApplication *one;
	INetFwOpenPorts *ports;
	INetFwOpenPort *port;
	IDispatch *plain;
	OLECHAR *member = L"Rules";
	DISPID id;
	DISPPARAMS none = {0};
	VARIANT answer, narrow;
	VARIANT_BOOL enabled;
	BSTR text;
	LONG before, count, number;
	CLSID class;
	run(L"netsh advfirewall firewall delete rule name=\"Raven Probe Rule\"");
	CHECK(run(L"netsh advfirewall firewall add rule name=\"Raven Probe Rule\" dir=in action=allow protocol=TCP localport=8080,9000-9010 program=\"C:\\probe\\server.exe\" enable=yes") == 0);
	CHECK(has("Ok."));
	CHECK(CLSIDFromProgID(L"HNetCfg.FwPolicy2", &class) == S_OK && IsEqualGUID(&class, &CLSID_NetFwPolicy2));
	CHECK(CoCreateInstance(&class, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)&policy) == S_OK);
	CHECK(INetFwPolicy2_get_FirewallEnabled(policy, NET_FW_PROFILE2_PUBLIC, &enabled) == S_OK && enabled == VARIANT_TRUE);
	CHECK(INetFwPolicy2_get_Rules(policy, &rules) == S_OK);
	CHECK(INetFwRules_Item(rules, name, &rule) == S_OK);
	CHECK(INetFwRule_get_ApplicationName(rule, &text) == S_OK && !lstrcmpW(text, program));
	CHECK(INetFwRule_get_LocalPorts(rule, &text) == S_OK && !lstrcmpW(text, L"8080,9000-9010"));
	CHECK(INetFwRule_get_Protocol(rule, &number) == S_OK && number == NET_FW_IP_PROTOCOL_TCP);
	CHECK(INetFwRule_get_Enabled(rule, &enabled) == S_OK && enabled == VARIANT_TRUE);
	/* What is changed on a rule of the list is so for everyone. */
	CHECK(INetFwRule_put_Enabled(rule, VARIANT_FALSE) == S_OK);
	INetFwRule_Release(rule);
	CHECK(run(L"netsh advfirewall firewall show rule name=\"Raven Probe Rule\"") == 0 && has("Raven Probe Rule") && has("8080,9000-9010"));
	CHECK(INetFwRules_get_Count(rules, &before) == S_OK && before >= 1);
	CHECK(run(L"netsh advfirewall firewall delete rule name=\"Raven Probe Rule\"") == 0 && has("Deleted 1 rule(s)."));
	CHECK(run(L"netsh advfirewall firewall delete rule name=\"Raven Probe Rule\"") == 1 && has("No rules match"));
	CHECK(INetFwRules_get_Count(rules, &count) == S_OK && count == before - 1);
	CHECK(INetFwRules_Item(rules, name, &rule) == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) && !rule);
	/* By name, as scripts do. */
	CHECK(INetFwPolicy2_QueryInterface(policy, &IID_IDispatch, (void **)&plain) == S_OK);
	CHECK(IDispatch_GetIDsOfNames(plain, &IID_NULL, &member, 1, 0, &id) == S_OK);
	CHECK(IDispatch_Invoke(plain, id, &IID_NULL, 0, DISPATCH_PROPERTYGET, &none, &answer, NULL, NULL) == S_OK && answer.vt == VT_DISPATCH);
	VariantClear(&answer);
	IDispatch_Release(plain);
	/* The interfaces of Windows XP over the same rules. */
	CHECK(CoCreateInstance(&CLSID_NetFwMgr, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwMgr, (void **)&manager) == S_OK);
	CHECK(INetFwMgr_get_LocalPolicy(manager, &local) == S_OK && INetFwPolicy_get_CurrentProfile(local, &profile) == S_OK);
	CHECK(INetFwProfile_get_AuthorizedApplications(profile, &programs) == S_OK);
	CHECK(CoCreateInstance(&CLSID_NetFwAuthorizedApplication, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwAuthorizedApplication, (void **)&one) == S_OK);
	CHECK(INetFwAuthorizedApplications_Add(programs, one) == E_INVALIDARG);
	CHECK(INetFwAuthorizedApplication_put_Name(one, name) == S_OK && INetFwAuthorizedApplication_put_ProcessImageFileName(one, program) == S_OK);
	CHECK(INetFwAuthorizedApplications_Add(programs, one) == S_OK);
	INetFwAuthorizedApplication_Release(one);
	CHECK(INetFwAuthorizedApplications_Item(programs, program, &one) == S_OK);
	CHECK(INetFwAuthorizedApplication_get_Enabled(one, &enabled) == S_OK && enabled == VARIANT_TRUE);
	INetFwAuthorizedApplication_Release(one);
	CHECK(INetFwMgr_IsPortAllowed(manager, program, NET_FW_IP_VERSION_ANY, 7777, NULL, NET_FW_IP_PROTOCOL_UDP, &answer, &narrow) == S_OK);
	CHECK(answer.vt == VT_BOOL && answer.boolVal == VARIANT_TRUE && narrow.vt == VT_BOOL && narrow.boolVal == VARIANT_FALSE);
	CHECK(INetFwRules_get_Count(rules, &count) == S_OK && count == before + 1);
	CHECK(run(L"netsh firewall delete allowedprogram C:\\probe\\server.exe") == 0);
	run(L"netsh http delete urlacl url=http://+:8099/probe/");
	CHECK(run(L"netsh http add urlacl url=http://+:8099/probe/ user=Everyone") == 0 && has("successfully added"));
	CHECK(run(L"netsh http add urlacl url=http://+:8099/probe/ user=Everyone") == 1);
	CHECK(run(L"netsh http show urlacl") == 0 && has("http://+:8099/probe/") && has("D:(A;;GX;;;S-1-1-0)"));
	CHECK(run(L"netsh http delete urlacl url=http://+:8099/probe/") == 0 && run(L"netsh http delete urlacl url=http://+:8099/probe/") == 1);
	CHECK(INetFwAuthorizedApplications_Item(programs, program, &one) == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
	CHECK(run(L"netsh firewall add portopening TCP 7070 \"Raven Probe Port\"") == 0);
	CHECK(INetFwProfile_get_GloballyOpenPorts(profile, &ports) == S_OK);
	CHECK(INetFwOpenPorts_Item(ports, 7070, NET_FW_IP_PROTOCOL_TCP, &port) == S_OK);
	CHECK(INetFwOpenPort_get_Name(port, &text) == S_OK && !lstrcmpW(text, L"Raven Probe Port"));
	CHECK(INetFwOpenPorts_Remove(ports, 7070, NET_FW_IP_PROTOCOL_TCP) == S_OK);
	CHECK(INetFwOpenPorts_Item(ports, 7070, NET_FW_IP_PROTOCOL_TCP, &port) == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
	return 0;
}

static int check_tasks(void)
{
	run(L"schtasks /Delete /TN RavenProbe\\Daily /F");
	CHECK(run(L"schtasks /Create /TN RavenProbe\\Daily /TR \"\\\"C:\\probe\\task.exe\\\" /quiet\" /SC DAILY /ST 10:30") == 0 && has("successfully been created"));
	CHECK(run(L"schtasks /Query /TN RavenProbe\\Daily") == 0 && has("Daily") && has("Ready"));
	CHECK(run(L"schtasks /Query /TN RavenProbe\\Daily /XML") == 0 && has("C:\\probe\\task.exe") && has("/quiet") && has("T10:30:00"));
	CHECK(run(L"schtasks /Change /TN RavenProbe\\Daily /DISABLE") == 0);
	CHECK(run(L"schtasks /Query /TN RavenProbe\\Daily /FO LIST") == 0 && has("Disabled"));
	CHECK(run(L"schtasks /Delete /TN RavenProbe\\Daily /F") == 0);
	CHECK(run(L"schtasks /Query /TN RavenProbe\\Daily") == 1 && has("cannot find the file"));
	return 0;
}

/* "Hello, Hello, Hello!": seven letters as they are, twelve from what came before, and the last. */
static const BYTE pressed[] = {'S', 'Z', 'D', 'D', 0x88, 0xf0, 0x27, 0x33, 'A', 't', 20, 0, 0, 0, 0x7f, 'H', 'e', 'l', 'l', 'o', ',', ' ', 0xf0, 0xf9, 0x01, '!'};

static BOOL greets(const char *name)
{
	const HANDLE file = CreateFileA(name, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
	char text[32] = "";
	DWORD got = 0;
	ReadFile(file, text, sizeof text - 1, &got, NULL);
	CloseHandle(file);
	return got == 20 && !lstrcmpA(text, "Hello, Hello, Hello!");
}

static int check_expansion(void)
{
	const HANDLE file = CreateFileA("raven-hello.tx_", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	const HMODULE library = LoadLibraryW(L"lz32.dll");
	INT (WINAPI *const open)(LPSTR, LPOFSTRUCT, WORD) = (void *)GetProcAddress(library, "LZOpenFileA");
	INT (WINAPI *const read)(INT, LPSTR, INT) = (void *)GetProcAddress(library, "LZRead");
	LONG (WINAPI *const seek)(INT, LONG, INT) = (void *)GetProcAddress(library, "LZSeek");
	LONG (WINAPI *const copy)(INT, INT) = (void *)GetProcAddress(library, "LZCopy");
	void (WINAPI *const close)(INT) = (void *)GetProcAddress(library, "LZClose");
	INT (WINAPI *const expanded)(LPSTR, LPSTR) = (void *)GetProcAddress(library, "GetExpandedNameA");
	OFSTRUCT about;
	char text[MAX_PATH] = "";
	DWORD done;
	INT from, to;
	CHECK(file != INVALID_HANDLE_VALUE && WriteFile(file, pressed, sizeof pressed, &done, NULL));
	CloseHandle(file);
	CHECK(open && read && seek && copy && close && expanded);
	CHECK(expanded("raven-hello.tx_", text) == 1 && !lstrcmpiA(text + lstrlenA(text) - 15, "raven-hello.txt"));
	CHECK((from = open("raven-hello.tx_", &about, OF_READ)) >= 0);
	CHECK(seek(from, 7, 0) == 7);
	ZeroMemory(text, sizeof text);
	CHECK(read(from, text, 5) == 5 && !lstrcmpA(text, "Hello"));
	CHECK(seek(from, 0, 0) == 0);
	CHECK((to = open("raven-copied.txt", &about, OF_CREATE)) >= 0);
	CHECK(copy(from, to) == 20);
	close(from);
	close(to);
	CHECK(greets("raven-copied.txt"));
	CHECK(run(L"expand raven-hello.tx_ raven-hello.out") == 0 && greets("raven-hello.out"));
	DeleteFileA("raven-hello.tx_");
	DeleteFileA("raven-hello.out");
	DeleteFileA("raven-copied.txt");
	return 0;
}

static int check_the_rest(void)
{
	CHECK(run(L"wmic os get Caption /value") == 0 && has("Caption="));
	CHECK(run(L"wmic process where \"ProcessId=0\" get Name") == 0);
	CHECK(run(L"wmic nonsense get Name") == 1);
	CHECK(run(L"ipconfig") == 0 && has("Windows IP Configuration"));
	CHECK(run(L"ping -n") == 1);
	CHECK(run(L"shutdown /?") == 0 && has("Usage"));
	CHECK(run(L"net localgroup") == 0);
	CHECK(run(L"systeminfo") == 0 && has("OS Name:") && has("System Type:"));
	CHECK(run(L"wusa missing.msu /quiet") != 0);
	return 0;
}

/* Notepad opens a file and stays; it lies in the Windows folder as well as in the system's. */
static int check_notepad(void)
{
	WCHAR path[MAX_PATH], line[] = L"notepad raven-note.txt";
	STARTUPINFOW about = {sizeof about};
	PROCESS_INFORMATION made;
	DWORD done;
	const HANDLE file = CreateFileW(L"raven-note.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	CHECK(file != INVALID_HANDLE_VALUE && WriteFile(file, "one\r\ntwo", 8, &done, NULL));
	CloseHandle(file);
	GetWindowsDirectoryW(path, MAX_PATH);
	lstrcatW(path, L"\\notepad.exe");
	CHECK(GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES);
	CHECK(CreateProcessW(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &about, &made));
	CHECK(WaitForSingleObject(made.hProcess, 1500) == WAIT_TIMEOUT);
	TerminateProcess(made.hProcess, 0);
	WaitForSingleObject(made.hProcess, INFINITE);
	CloseHandle(made.hThread);
	CloseHandle(made.hProcess);
	DeleteFileW(L"raven-note.txt");
	return 0;
}

void raven_entry(void)
{
	static int (*const parts[])(void) = {check_services, check_access, check_firewall, check_tasks, check_expansion, check_the_rest, check_notepad};
	static const char *const names[] = {"services", "access", "firewall", "tasks", "expansion", "the rest", "notepad"};
	const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
	char line[256];
	DWORD done;
	int index, failures = 0;
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	for (index = 0; index < 7; ++index) {
		const int failed = parts[index]();
		if (!failed)
			continue;
		++failures;
		WriteFile(output, line, wsprintfA(line, "FAIL %s, line %d; the last tool said:\r\n", names[index], failed), &done, NULL);
		WriteFile(output, said, lstrlenA(said), &done, NULL);
	}
	if (!failures)
		WriteFile(output, line, wsprintfA(line, "%d checks passed\r\n", checks), &done, NULL);
	ExitProcess(failures);
}
