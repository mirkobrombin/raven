/* svchost.exe: the program Windows runs its shared services in, and TrustedInstaller.exe, the Windows Modules Installer, from one source.
 * The service manager names the service with -s, as Windows does for a service that has a process of its own; its library is the
 * ServiceDll of its Parameters key, entered at ServiceMain or at the name there. */

#include "tool.h"

/* What the services of Windows without a library here do is done elsewhere: updates and transfers by the libraries programs reach them
 * through, servicing packages by dism. The service is there for the installers that look for it, start it and wait until it runs. It
 * stops when told to, and on its own once idle for ten minutes. */
static SERVICE_STATUS_HANDLE idle_handle;
static HANDLE idle_stop;
static WCHAR *service_name;

static void report(DWORD state)
{
	SERVICE_STATUS status = {SERVICE_WIN32_SHARE_PROCESS, state, state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0};
	SetServiceStatus(idle_handle, &status);
}

static DWORD WINAPI idle_control(DWORD control, DWORD type UNUSED, void *data UNUSED, void *context UNUSED)
{
	if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
		report(SERVICE_STOP_PENDING);
		SetEvent(idle_stop);
		return NO_ERROR;
	}
	return control == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

static void WINAPI idle_main(DWORD count UNUSED, WCHAR **arguments UNUSED)
{
	idle_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
	idle_handle = RegisterServiceCtrlHandlerExW(service_name, idle_control, NULL);
	if (!idle_handle)
		return;
	report(SERVICE_RUNNING);
	WaitForSingleObject(idle_stop, 10 * 60 * 1000);
	report(SERVICE_STOPPED);
}

/* A text value of the service's Parameters key, with its variables expanded; NULL when there is none. */
static WCHAR *parameter(const WCHAR *name)
{
	struct Text path = {0};
	text_put(&path, L"SYSTEM\\CurrentControlSet\\Services\\");
	text_put(&path, service_name);
	text_put(&path, L"\\Parameters");
	WCHAR *key = text_take(&path), *value = allocate(32768 * sizeof(WCHAR));
	DWORD size = 32768 * sizeof(WCHAR);
	const LSTATUS status = RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, value, &size);
	release(key);
	if (!status && *value)
		return value;
	release(value);
	return NULL;
}

/* The main function of the service: that of its library, or the idle one for a service that names none. */
static LPSERVICE_MAIN_FUNCTIONW service_entry(void)
{
	WCHAR *library = parameter(L"ServiceDll"), *wanted = parameter(L"ServiceMain");
	char entry[256] = "ServiceMain";
	if (!library)
		return idle_main;
	const HMODULE module = LoadLibraryExW(library, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!module)
		return NULL;
	if (wanted && !WideCharToMultiByte(CP_ACP, 0, wanted, -1, entry, sizeof(entry), NULL, NULL))
		return NULL;
	return (LPSERVICE_MAIN_FUNCTIONW)(void *)GetProcAddress(module, entry);
}

int raven_tool_entry(void)
{
	struct Arguments arguments = {0};
	start_tool();
	read_arguments(&arguments);
#ifdef RAVEN_TRUSTED_INSTALLER
	service_name = copy_of(L"TrustedInstaller");
#else
	for (DWORD index = 0; index + 1 < arguments.count; ++index)
		if (switch_is(arguments.items[index], L"/s"))
			service_name = arguments.items[index + 1];
#endif
	if (!service_name)
		ExitProcess(ERROR_INVALID_PARAMETER);
	const LPSERVICE_MAIN_FUNCTIONW entry = service_entry();
	if (!entry)
		ExitProcess(GetLastError());
	const SERVICE_TABLE_ENTRYW table[] = {{service_name, entry}, {NULL, NULL}};
	ExitProcess(StartServiceCtrlDispatcherW(table) ? NO_ERROR : GetLastError());
	return 0;
}
