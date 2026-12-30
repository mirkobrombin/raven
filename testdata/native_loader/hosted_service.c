/* A service in a library, as svchost.exe runs one: its main function says so in the registry, with the arguments it was started with, and
 * runs until it is told to stop. */
#include <windows.h>

static SERVICE_STATUS_HANDLE handle;
static HANDLE stop;

BOOL WINAPI raven_library_entry(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)instance, (void)reason, (void)reserved;
	return TRUE;
}

static void report(DWORD state)
{
	SERVICE_STATUS status = {SERVICE_WIN32_SHARE_PROCESS, state, state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP : 0};
	SetServiceStatus(handle, &status);
}

static DWORD WINAPI control(DWORD code, DWORD type, void *data, void *context)
{
	(void)type, (void)data, (void)context;
	if (code == SERVICE_CONTROL_STOP)
		SetEvent(stop);
	return NO_ERROR;
}

__declspec(dllexport) void WINAPI HostedMain(DWORD count, WCHAR **arguments)
{
	stop = CreateEventW(NULL, TRUE, FALSE, NULL);
	handle = RegisterServiceCtrlHandlerExW(arguments[0], control, NULL);
	RegSetKeyValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\RavenHosted", L"Service", REG_SZ, arguments[0], (lstrlenW(arguments[0]) + 1) * 2);
	RegSetKeyValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\RavenHosted", L"Arguments", REG_DWORD, &count, sizeof(count));
	report(SERVICE_RUNNING);
	WaitForSingleObject(stop, INFINITE);
	report(SERVICE_STOPPED);
}
