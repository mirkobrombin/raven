// The services every Windows has beside the installer's: their programs are where the registry says, and each starts, runs and stops. Then
// a service of a library of its own, hosted-service.dll beside the program, which the shared host runs at the entry its key names.
// Returns 0, or the line of the first check that failed.
#define _WIN32_WINNT 0x0A00
#include <windows.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static DWORD wait_for(SC_HANDLE service, DWORD state)
{
	SERVICE_STATUS status = {0};
	for (int tries = 0; tries < 200; ++tries) {
		if (!QueryServiceStatus(service, &status) || status.dwCurrentState == state)
			break;
		Sleep(100);
	}
	return status.dwCurrentState;
}

static int check_run(SC_HANDLE manager, const WCHAR *name, BOOL wide)
{
	const char *narrow_arguments[] = {"one", "two"};
	SERVICE_STATUS status;
	SC_HANDLE service = OpenServiceW(manager, name, SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
	CHECK(service);
	CHECK(QueryServiceStatus(service, &status) && status.dwCurrentState == SERVICE_STOPPED);
	CHECK(wide ? StartServiceW(service, 0, NULL) : StartServiceA(service, 2, narrow_arguments));
	CHECK(wait_for(service, SERVICE_RUNNING) == SERVICE_RUNNING);
	CHECK(ControlService(service, SERVICE_CONTROL_STOP, &status));
	CHECK(wait_for(service, SERVICE_STOPPED) == SERVICE_STOPPED);
	CloseServiceHandle(service);
	return 0;
}

static int check_hosted(SC_HANDLE manager)
{
	static const WCHAR parameters[] = L"SYSTEM\\CurrentControlSet\\Services\\RavenHosted\\Parameters";
	WCHAR library[MAX_PATH], said[64];
	DWORD size = GetModuleFileNameW(NULL, library, MAX_PATH), count = 0;
	int failed;
	while (size && library[size - 1] != L'\\')
		--size;
	lstrcpyW(library + size, L"hosted-service.dll");
	SC_HANDLE service = CreateServiceW(manager, L"RavenHosted", L"Raven hosted", SERVICE_ALL_ACCESS, SERVICE_WIN32_SHARE_PROCESS,
		SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, L"%SystemRoot%\\System32\\svchost.exe -k raven -p", NULL, NULL, NULL, NULL, NULL);
	CHECK(service);
	CHECK(!RegSetKeyValueW(HKEY_LOCAL_MACHINE, parameters, L"ServiceDll", REG_EXPAND_SZ, library, (lstrlenW(library) + 1) * 2));
	CHECK(!RegSetKeyValueW(HKEY_LOCAL_MACHINE, parameters, L"ServiceMain", REG_SZ, L"HostedMain", sizeof(L"HostedMain")));
	if ((failed = check_run(manager, L"RavenHosted", FALSE)))
		return failed + 1000;
	size = sizeof(said);
	CHECK(!RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\RavenHosted", L"Service", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, NULL, said, &size));
	CHECK(!lstrcmpW(said, L"RavenHosted"));
	size = sizeof(count);
	CHECK(!RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\RavenHosted", L"Arguments", RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, NULL, &count, &size));
	CHECK(count == 3);
	CHECK(DeleteService(service));
	CloseServiceHandle(service);
	CHECK(!OpenServiceW(manager, L"RavenHosted", SERVICE_QUERY_STATUS) && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST);
	return 0;
}

int raven_entry(void)
{
	static const WCHAR *const names[] = {L"wuauserv", L"TrustedInstaller", L"BITS"};
	int failed;
	SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
	CHECK(manager);
	CHECK(GetFileAttributesW(L"C:\\Windows\\System32\\svchost.exe") != INVALID_FILE_ATTRIBUTES);
	CHECK(GetFileAttributesW(L"C:\\Windows\\servicing\\TrustedInstaller.exe") != INVALID_FILE_ATTRIBUTES);
	for (int index = 0; index < 3; ++index)
		if ((failed = check_run(manager, names[index], TRUE)))
			return failed + 1000 * (index + 2);
	if ((failed = check_hosted(manager)))
		return failed;
	CloseServiceHandle(manager);
	return 0;
}
