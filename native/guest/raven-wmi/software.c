/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven management instrumentation component: what runs on the machine and what is installed on it, with the methods that change it. */
#include "wmi.h"
#include <winsvc.h>
#include <winspool.h>
#include <winver.h>
#include <sddl.h>
#include <psapi.h>
#include <msi.h>

static const IID object_iid = {0xdc12a681, 0x737f, 0x11cf, {0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};

static const class_property service[] = {
	{L"AcceptPause", CIM_BOOLEAN}, {L"AcceptStop", CIM_BOOLEAN}, {L"Caption", CIM_STRING}, {L"CreationClassName", CIM_STRING}, {L"DelayedAutoStart", CIM_BOOLEAN},
	{L"Description", CIM_STRING}, {L"DesktopInteract", CIM_BOOLEAN}, {L"DisplayName", CIM_STRING}, {L"ErrorControl", CIM_STRING}, {L"ExitCode", CIM_UINT32},
	{L"Name", CIM_STRING, TRUE}, {L"PathName", CIM_STRING}, {L"ProcessId", CIM_UINT32}, {L"ServiceSpecificExitCode", CIM_UINT32}, {L"ServiceType", CIM_STRING},
	{L"Started", CIM_BOOLEAN}, {L"StartMode", CIM_STRING}, {L"StartName", CIM_STRING}, {L"State", CIM_STRING}, {L"Status", CIM_STRING}, {L"SystemName", CIM_STRING},
	{L"TagId", CIM_UINT32},
};
static const class_property account[] = {
	{L"AccountType", CIM_UINT32}, {L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"Disabled", CIM_BOOLEAN}, {L"Domain", CIM_STRING, TRUE},
	{L"FullName", CIM_STRING}, {L"LocalAccount", CIM_BOOLEAN}, {L"Lockout", CIM_BOOLEAN}, {L"Name", CIM_STRING, TRUE}, {L"PasswordChangeable", CIM_BOOLEAN},
	{L"PasswordExpires", CIM_BOOLEAN}, {L"PasswordRequired", CIM_BOOLEAN}, {L"SID", CIM_STRING}, {L"SIDType", CIM_UINT8}, {L"Status", CIM_STRING},
};
static const class_property identity[] = {
	{L"AccountName", CIM_STRING}, {L"BinaryRepresentation", CIM_UINT8 | CIM_FLAG_ARRAY}, {L"ReferencedDomainName", CIM_STRING}, {L"SID", CIM_STRING, TRUE},
	{L"SidLength", CIM_UINT32},
};
static const class_property profile[] = {
	{L"LastUseTime", CIM_DATETIME}, {L"Loaded", CIM_BOOLEAN}, {L"LocalPath", CIM_STRING}, {L"SID", CIM_STRING, TRUE}, {L"Special", CIM_BOOLEAN}, {L"Status", CIM_UINT32},
};
static const class_property page_file[] = {
	{L"AllocatedBaseSize", CIM_UINT32}, {L"Caption", CIM_STRING}, {L"CurrentUsage", CIM_UINT32}, {L"Description", CIM_STRING}, {L"Name", CIM_STRING, TRUE},
	{L"PeakUsage", CIM_UINT32}, {L"TempPageFile", CIM_BOOLEAN},
};
static const class_property printer[] = {
	{L"Attributes", CIM_UINT32}, {L"Caption", CIM_STRING}, {L"Comment", CIM_STRING}, {L"Default", CIM_BOOLEAN}, {L"DeviceID", CIM_STRING, TRUE},
	{L"DriverName", CIM_STRING}, {L"HorizontalResolution", CIM_UINT32}, {L"JobCountSinceLastReset", CIM_UINT32}, {L"Local", CIM_BOOLEAN}, {L"Location", CIM_STRING},
	{L"Name", CIM_STRING}, {L"Network", CIM_BOOLEAN}, {L"PortName", CIM_STRING}, {L"PrinterState", CIM_UINT32}, {L"PrinterStatus", CIM_UINT16},
	{L"PrintProcessor", CIM_STRING}, {L"Shared", CIM_BOOLEAN}, {L"ShareName", CIM_STRING}, {L"VerticalResolution", CIM_UINT32}, {L"WorkOffline", CIM_BOOLEAN},
};
static const class_property hot_fix[] = {
	{L"Caption", CIM_STRING}, {L"CSName", CIM_STRING}, {L"Description", CIM_STRING}, {L"HotFixID", CIM_STRING, TRUE}, {L"InstalledBy", CIM_STRING},
	{L"InstalledOn", CIM_STRING}, {L"ServicePackInEffect", CIM_STRING},
};
static const class_property clock[] = {
	{L"Day", CIM_UINT32}, {L"DayOfWeek", CIM_UINT32}, {L"Hour", CIM_UINT32}, {L"Milliseconds", CIM_UINT32}, {L"Minute", CIM_UINT32}, {L"Month", CIM_UINT32},
	{L"Quarter", CIM_UINT32}, {L"Second", CIM_UINT32}, {L"WeekInMonth", CIM_UINT32}, {L"Year", CIM_UINT32},
};
static const class_property time_zone[] = {
	{L"Bias", CIM_SINT32}, {L"Caption", CIM_STRING}, {L"DaylightBias", CIM_SINT32}, {L"DaylightName", CIM_STRING}, {L"Description", CIM_STRING},
	{L"StandardBias", CIM_UINT32}, {L"StandardName", CIM_STRING, TRUE},
};
static const class_property environment[] = {
	{L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"Name", CIM_STRING, TRUE}, {L"Status", CIM_STRING}, {L"SystemVariable", CIM_BOOLEAN},
	{L"UserName", CIM_STRING, TRUE}, {L"VariableValue", CIM_STRING},
};
static const class_property startup[] = {
	{L"Caption", CIM_STRING}, {L"Command", CIM_STRING, TRUE}, {L"Description", CIM_STRING}, {L"Location", CIM_STRING, TRUE}, {L"Name", CIM_STRING, TRUE},
	{L"User", CIM_STRING, TRUE}, {L"UserSID", CIM_STRING},
};
static const class_property product[] = {
	{L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"HelpLink", CIM_STRING}, {L"IdentifyingNumber", CIM_STRING, TRUE}, {L"InstallDate", CIM_STRING},
	{L"InstallLocation", CIM_STRING}, {L"InstallSource", CIM_STRING}, {L"InstallState", CIM_SINT16}, {L"Language", CIM_STRING}, {L"LocalPackage", CIM_STRING},
	{L"Name", CIM_STRING, TRUE}, {L"PackageCode", CIM_STRING}, {L"PackageName", CIM_STRING}, {L"ProductID", CIM_STRING}, {L"RegCompany", CIM_STRING},
	{L"RegOwner", CIM_STRING}, {L"URLInfoAbout", CIM_STRING}, {L"URLUpdateInfo", CIM_STRING}, {L"Vendor", CIM_STRING}, {L"Version", CIM_STRING, TRUE},
};
static const class_property assessment[] = {
	{L"CPUScore", CIM_REAL32}, {L"D3DScore", CIM_REAL32}, {L"DiskScore", CIM_REAL32}, {L"GraphicsScore", CIM_REAL32}, {L"MemoryScore", CIM_REAL32},
	{L"TimeTaken", CIM_STRING, TRUE}, {L"WinSATAssessmentState", CIM_UINT32}, {L"WinSPRLevel", CIM_REAL32},
};
static const class_property licence[] = {
	{L"ApplicationId", CIM_STRING}, {L"Description", CIM_STRING}, {L"ID", CIM_STRING, TRUE}, {L"LicenseIsAddon", CIM_BOOLEAN}, {L"LicenseStatus", CIM_UINT32},
	{L"Name", CIM_STRING}, {L"PartialProductKey", CIM_STRING},
};
static const class_property protection[] = {
	{L"displayName", CIM_STRING}, {L"instanceGuid", CIM_STRING, TRUE}, {L"pathToSignedProductExe", CIM_STRING}, {L"pathToSignedReportingExe", CIM_STRING},
	{L"productState", CIM_UINT32}, {L"timestamp", CIM_STRING},
};

/* The class every method answers with alone: how it went. */
static const class_property return_value[] = {{L"ReturnValue", CIM_UINT32}};
static const class_schema result = {L"__PARAMETERS", PROPERTIES(return_value)};

static HRESULT answer(class_object *out, DWORD value)
{
	put_number(out, L"ReturnValue", value);
	return S_OK;
}

/* ---- services and drivers ---- */

enum { DRIVERS = SERVICE_KERNEL_DRIVER | SERVICE_FILE_SYSTEM_DRIVER };

static const WCHAR *service_kind(DWORD type)
{
	switch (type & ~SERVICE_INTERACTIVE_PROCESS) {
	case SERVICE_KERNEL_DRIVER: return L"Kernel Driver";
	case SERVICE_FILE_SYSTEM_DRIVER: return L"File System Driver";
	case SERVICE_WIN32_OWN_PROCESS: return L"Own Process";
	case SERVICE_WIN32_SHARE_PROCESS: return L"Share Process";
	default: return L"Unknown";
	}
}

static const WCHAR *service_state(DWORD state)
{
	static const WCHAR *const names[] = {L"Unknown", L"Stopped", L"Start Pending", L"Stop Pending", L"Running", L"Continue Pending", L"Pause Pending", L"Paused"};
	return names[state < ARRAYSIZE(names) ? state : 0];
}

/* A start mode goes by one name in the property and, for the automatic one, by another in the method that sets it. */
static const WCHAR *const start_modes[] = {L"Boot", L"System", L"Auto", L"Manual", L"Disabled"};

static void put_configuration(class_object *object, SC_HANDLE manager, const WCHAR *name)
{
	static const WCHAR *const controls[] = {L"Ignore", L"Normal", L"Severe", L"Critical"};
	const SC_HANDLE handle = OpenServiceW(manager, name, SERVICE_QUERY_CONFIG);
	DWORD size = 8192;
	BYTE *block = handle ? wmi_alloc(size) : NULL;
	const QUERY_SERVICE_CONFIGW *config = (const QUERY_SERVICE_CONFIGW *)block;
	if (block && QueryServiceConfigW(handle, (QUERY_SERVICE_CONFIGW *)block, size, &size)) {
		put_text(object, L"PathName", config->lpBinaryPathName);
		put_text(object, L"StartName", config->lpServiceStartName);
		put_text(object, L"StartMode", start_modes[config->dwStartType < ARRAYSIZE(start_modes) ? config->dwStartType : 4]);
		put_text(object, L"ErrorControl", controls[config->dwErrorControl < ARRAYSIZE(controls) ? config->dwErrorControl : 0]);
		put_number(object, L"TagId", config->dwTagId);
	}
	size = 8192;
	if (block && QueryServiceConfig2W(handle, SERVICE_CONFIG_DESCRIPTION, block, size, &size))
		put_text(object, L"Description", ((const SERVICE_DESCRIPTIONW *)block)->lpDescription);
	size = 8192;
	if (block && QueryServiceConfig2W(handle, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, block, size, &size))
		put_number(object, L"DelayedAutoStart", ((const SERVICE_DELAYED_AUTO_START_INFO *)block)->fDelayedAutostart);
	wmi_free(block);
	if (handle)
		CloseServiceHandle(handle);
}

static void fill_services(const class_schema *schema, instance_list *list)
{
	const DWORD kinds = same_text(schema->name, L"Win32_SystemDriver") ? DRIVERS : SERVICE_WIN32;
	const SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);
	DWORD size = 0, count = 0, resume = 0;
	WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1];
	if (!manager)
		return;
	computer_name(computer, ARRAYSIZE(computer));
	EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, kinds, SERVICE_STATE_ALL, NULL, 0, &size, &count, &resume, NULL);
	resume = 0;
	ENUM_SERVICE_STATUS_PROCESSW *all = size ? wmi_alloc(size) : NULL;
	if (!all || !EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, kinds, SERVICE_STATE_ALL, (BYTE *)all, size, &size, &count, &resume, NULL))
		count = 0;
	for (DWORD i = 0; i < count; i++) {
		const SERVICE_STATUS_PROCESS *status = &all[i].ServiceStatusProcess;
		class_object *object;
		if ((list->wanted && !same_text(list->wanted, all[i].lpServiceName)) || !(object = make_object(schema, TRUE)))
			continue;
		put_text(object, L"Name", all[i].lpServiceName);
		put_text(object, L"DisplayName", all[i].lpDisplayName);
		put_text(object, L"Caption", all[i].lpDisplayName);
		put_text(object, L"Description", all[i].lpDisplayName);
		put_text(object, L"CreationClassName", schema->name);
		put_text(object, L"SystemName", computer);
		put_text(object, L"ServiceType", service_kind(status->dwServiceType));
		put_text(object, L"State", service_state(status->dwCurrentState));
		put_text(object, L"Status", L"OK");
		put_number(object, L"Started", status->dwCurrentState != SERVICE_STOPPED);
		put_number(object, L"AcceptPause", (status->dwControlsAccepted & SERVICE_ACCEPT_PAUSE_CONTINUE) != 0);
		put_number(object, L"AcceptStop", (status->dwControlsAccepted & SERVICE_ACCEPT_STOP) != 0);
		put_number(object, L"DesktopInteract", (status->dwServiceType & SERVICE_INTERACTIVE_PROCESS) != 0);
		put_number(object, L"ExitCode", status->dwWin32ExitCode);
		put_number(object, L"ServiceSpecificExitCode", status->dwServiceSpecificExitCode);
		put_number(object, L"ProcessId", status->dwProcessId);
		put_configuration(object, manager, all[i].lpServiceName);
		add_instance(list, object);
	}
	wmi_free(all);
	CloseServiceHandle(manager);
}

/* The number the methods of a service answer with for what went wrong. */
static DWORD service_answer(DWORD error)
{
	switch (error) {
	case ERROR_SUCCESS: return 0;
	case ERROR_CALL_NOT_IMPLEMENTED: return 1;
	case ERROR_ACCESS_DENIED: return 2;
	case ERROR_DEPENDENT_SERVICES_RUNNING: return 3;
	case ERROR_INVALID_SERVICE_CONTROL: return 4;
	case ERROR_SERVICE_CANNOT_ACCEPT_CTRL: return 5;
	case ERROR_SERVICE_NOT_ACTIVE: return 6;
	case ERROR_SERVICE_REQUEST_TIMEOUT: return 7;
	case ERROR_PATH_NOT_FOUND:
	case ERROR_FILE_NOT_FOUND: return 9;
	case ERROR_SERVICE_ALREADY_RUNNING: return 10;
	case ERROR_SERVICE_DATABASE_LOCKED: return 11;
	case ERROR_SERVICE_DEPENDENCY_DELETED: return 12;
	case ERROR_SERVICE_DEPENDENCY_FAIL: return 13;
	case ERROR_SERVICE_DISABLED: return 14;
	case ERROR_SERVICE_LOGON_FAILED: return 15;
	case ERROR_SERVICE_MARKED_FOR_DELETE: return 16;
	case ERROR_SERVICE_NO_THREAD: return 17;
	case ERROR_CIRCULAR_DEPENDENCY: return 18;
	case ERROR_INVALID_PARAMETER: return 21;
	default: return 8;
	}
}

static SC_HANDLE open_service(const class_object *target, DWORD access)
{
	const WCHAR *name = text_of(target, L"Name");
	const SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
	const SC_HANDLE handle = manager && name ? OpenServiceW(manager, name, access) : NULL;
	const DWORD error = GetLastError();
	if (manager)
		CloseServiceHandle(manager);
	SetLastError(error);
	return handle;
}

static HRESULT close_service(SC_HANDLE handle, BOOL done, class_object *out)
{
	const DWORD error = done ? ERROR_SUCCESS : GetLastError();
	if (handle)
		CloseServiceHandle(handle);
	return answer(out, service_answer(error));
}

static HRESULT start_service(const class_object *target, const class_object *in, class_object *out)
{
	const SC_HANDLE handle = open_service(target, SERVICE_START);
	return close_service(handle, handle && StartServiceW(handle, 0, NULL), out);
}

static HRESULT control_service(const class_object *target, DWORD access, DWORD control, class_object *out)
{
	const SC_HANDLE handle = open_service(target, access);
	SERVICE_STATUS status;
	return close_service(handle, handle && ControlService(handle, control, &status), out);
}

static HRESULT stop_service(const class_object *target, const class_object *in, class_object *out)
{
	return control_service(target, SERVICE_STOP, SERVICE_CONTROL_STOP, out);
}

static HRESULT pause_service(const class_object *target, const class_object *in, class_object *out)
{
	return control_service(target, SERVICE_PAUSE_CONTINUE, SERVICE_CONTROL_PAUSE, out);
}

static HRESULT resume_service(const class_object *target, const class_object *in, class_object *out)
{
	return control_service(target, SERVICE_PAUSE_CONTINUE, SERVICE_CONTROL_CONTINUE, out);
}

static HRESULT interrogate_service(const class_object *target, const class_object *in, class_object *out)
{
	return control_service(target, SERVICE_INTERROGATE, SERVICE_CONTROL_INTERROGATE, out);
}

static HRESULT delete_service(const class_object *target, const class_object *in, class_object *out)
{
	const SC_HANDLE handle = open_service(target, DELETE);
	return close_service(handle, handle && DeleteService(handle), out);
}

static HRESULT change_start_mode(const class_object *target, const class_object *in, class_object *out)
{
	const WCHAR *mode = text_of(in, L"StartMode");
	DWORD kind = same_text(mode, L"Automatic") ? SERVICE_AUTO_START : 0;
	while (!same_text(mode, L"Automatic") && kind < ARRAYSIZE(start_modes) && !same_text(mode, start_modes[kind]))
		kind++;
	if (kind == ARRAYSIZE(start_modes))
		return answer(out, 21);
	const SC_HANDLE handle = open_service(target, SERVICE_CHANGE_CONFIG);
	return close_service(handle, handle && ChangeServiceConfigW(handle, SERVICE_NO_CHANGE, kind, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL, NULL, NULL, NULL), out);
}

static const class_property start_mode[] = {{L"StartMode", CIM_STRING}};
static const class_schema start_mode_in = {L"__PARAMETERS", PROPERTIES(start_mode)};
static const class_method service_methods[] = {
	{L"StartService", NULL, &result, FALSE, start_service}, {L"StopService", NULL, &result, FALSE, stop_service},
	{L"PauseService", NULL, &result, FALSE, pause_service}, {L"ResumeService", NULL, &result, FALSE, resume_service},
	{L"InterrogateService", NULL, &result, FALSE, interrogate_service}, {L"ChangeStartMode", &start_mode_in, &result, FALSE, change_start_mode},
	{L"Delete", NULL, &result, FALSE, delete_service},
};

/* ---- processes ---- */

/* The user a process runs as; the caller frees it. */
static TOKEN_USER *process_user(DWORD id)
{
	const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
	HANDLE token = NULL;
	TOKEN_USER *user = NULL;
	DWORD size = 0;
	if (process && OpenProcessToken(process, TOKEN_QUERY, &token)) {
		GetTokenInformation(token, TokenUser, NULL, 0, &size);
		user = size ? wmi_alloc(size) : NULL;
		if (user && !GetTokenInformation(token, TokenUser, user, size, &size)) {
			wmi_free(user);
			user = NULL;
		}
		CloseHandle(token);
	}
	if (process)
		CloseHandle(process);
	return user;
}

typedef struct account_name {
	WCHAR user[256], domain[256];
	SID_NAME_USE kind;
} account_name;

static BOOL name_account(PSID sid, account_name *name)
{
	DWORD user = ARRAYSIZE(name->user), domain = ARRAYSIZE(name->domain);
	return LookupAccountSidW(NULL, sid, name->user, &user, name->domain, &domain, &name->kind);
}

static HRESULT get_owner(const class_object *target, const class_object *in, class_object *out)
{
	TOKEN_USER *user = process_user(number_of(target, L"ProcessId", 0));
	account_name name;
	const BOOL named = user && name_account(user->User.Sid, &name);
	if (named) {
		put_text(out, L"User", name.user);
		put_text(out, L"Domain", name.domain);
	}
	wmi_free(user);
	return answer(out, named ? 0 : 2);
}

static HRESULT get_owner_sid(const class_object *target, const class_object *in, class_object *out)
{
	TOKEN_USER *user = process_user(number_of(target, L"ProcessId", 0));
	WCHAR *text = NULL;
	const BOOL named = user && ConvertSidToStringSidW(user->User.Sid, &text);
	if (named) {
		put_text(out, L"Sid", text);
		LocalFree(text);
	}
	wmi_free(user);
	return answer(out, named ? 0 : 2);
}

static HRESULT terminate_process(const class_object *target, const class_object *in, class_object *out)
{
	const HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, number_of(target, L"ProcessId", 0));
	const BOOL done = process && TerminateProcess(process, number_of(in, L"Reason", 0));
	const DWORD error = done ? 0 : GetLastError();
	if (process)
		CloseHandle(process);
	return answer(out, done ? 0 : error == ERROR_ACCESS_DENIED ? 2 : error == ERROR_INVALID_PARAMETER ? 9 : 8);
}

static HRESULT create_process(const class_object *target, const class_object *in, class_object *out)
{
	const WCHAR *line = text_of(in, L"CommandLine"), *folder = text_of(in, L"CurrentDirectory");
	const VARIANT *begin = value_of(in, L"ProcessStartupInformation");
	STARTUPINFOW info = {.cb = sizeof info};
	PROCESS_INFORMATION made;
	DWORD flags = 0;
	IWbemClassObject *how;
	VARIANT value;
	if (!line || !*line)
		return answer(out, 21);
	if (begin && V_VT(begin) == VT_UNKNOWN && V_UNKNOWN(begin) && SUCCEEDED(IUnknown_QueryInterface(V_UNKNOWN(begin), &object_iid, (void **)&how))) {
		if (SUCCEEDED(IWbemClassObject_Get(how, L"ShowWindow", 0, &value, NULL, NULL))) {
			if (V_VT(&value) == VT_I4) {
				info.dwFlags |= STARTF_USESHOWWINDOW;
				info.wShowWindow = (WORD)V_I4(&value);
			}
			VariantClear(&value);
		}
		if (SUCCEEDED(IWbemClassObject_Get(how, L"CreateFlags", 0, &value, NULL, NULL))) {
			if (V_VT(&value) == VT_I4)
				flags = V_I4(&value);
			VariantClear(&value);
		}
		IWbemClassObject_Release(how);
	}
	/* The function may write to the line it is given. */
	WCHAR *copy = wmi_copy(line, -1);
	if (!copy)
		return E_OUTOFMEMORY;
	const BOOL done = CreateProcessW(NULL, copy, NULL, NULL, FALSE, flags, NULL, folder && *folder ? folder : NULL, &info, &made);
	const DWORD error = done ? 0 : GetLastError();
	wmi_free(copy);
	if (!done)
		return answer(out, error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == ERROR_DIRECTORY ? 9 : error == ERROR_ACCESS_DENIED ? 2 :
			error == ERROR_PRIVILEGE_NOT_HELD ? 3 : 8);
	put_number(out, L"ProcessId", made.dwProcessId);
	CloseHandle(made.hThread);
	CloseHandle(made.hProcess);
	return answer(out, 0);
}

static const class_property create_in[] = {{L"CommandLine", CIM_STRING}, {L"CurrentDirectory", CIM_STRING}, {L"ProcessStartupInformation", CIM_OBJECT}};
static const class_property create_out[] = {{L"ProcessId", CIM_UINT32}, {L"ReturnValue", CIM_UINT32}};
static const class_property owner_out[] = {{L"Domain", CIM_STRING}, {L"ReturnValue", CIM_UINT32}, {L"User", CIM_STRING}};
static const class_property owner_sid_out[] = {{L"ReturnValue", CIM_UINT32}, {L"Sid", CIM_STRING}};
static const class_property terminate_in[] = {{L"Reason", CIM_UINT32}};
static const class_schema created_from = {L"__PARAMETERS", PROPERTIES(create_in)}, created = {L"__PARAMETERS", PROPERTIES(create_out)};
static const class_schema owner = {L"__PARAMETERS", PROPERTIES(owner_out)}, owner_sid = {L"__PARAMETERS", PROPERTIES(owner_sid_out)};
static const class_schema reason = {L"__PARAMETERS", PROPERTIES(terminate_in)};
const class_method process_methods[PROCESS_METHODS] = {
	{L"Create", &created_from, &created, TRUE, create_process}, {L"Terminate", &reason, &result, FALSE, terminate_process},
	{L"GetOwner", NULL, &owner, FALSE, get_owner}, {L"GetOwnerSid", NULL, &owner_sid, FALSE, get_owner_sid},
};
/* How a process begins, which a program makes one of and gives to Create. */
static const class_property process_startup[] = {
	{L"CreateFlags", CIM_UINT32}, {L"EnvironmentVariables", CIM_STRING | CIM_FLAG_ARRAY}, {L"ErrorMode", CIM_UINT16}, {L"FillAttribute", CIM_UINT32},
	{L"PriorityClass", CIM_UINT32}, {L"ShowWindow", CIM_UINT16}, {L"Title", CIM_STRING}, {L"WinstationDesktop", CIM_STRING}, {L"X", CIM_UINT32},
	{L"XCountChars", CIM_UINT32}, {L"XSize", CIM_UINT32}, {L"Y", CIM_UINT32}, {L"YCountChars", CIM_UINT32}, {L"YSize", CIM_UINT32},
};

/* ---- accounts ---- */

static void fill_accounts(const class_schema *schema, instance_list *list)
{
	TOKEN_USER *user = process_user(GetCurrentProcessId());
	account_name name;
	WCHAR text[520], *sid;
	class_object *object;
	if (user && name_account(user->User.Sid, &name) && (object = make_object(schema, TRUE))) {
		wsprintfW(text, L"%s\\%s", name.domain, name.user);
		put_text(object, L"Caption", text);
		put_text(object, L"Name", name.user);
		put_text(object, L"FullName", name.user);
		put_text(object, L"Domain", name.domain);
		put_text(object, L"Description", L"");
		put_text(object, L"Status", L"OK");
		if (ConvertSidToStringSidW(user->User.Sid, &sid)) {
			put_text(object, L"SID", sid);
			LocalFree(sid);
		}
		put_number(object, L"SIDType", name.kind);
		put_number(object, L"AccountType", 512);
		put_number(object, L"LocalAccount", 1);
		put_number(object, L"Disabled", 0);
		put_number(object, L"Lockout", 0);
		put_number(object, L"PasswordChangeable", 1);
		put_number(object, L"PasswordExpires", 0);
		put_number(object, L"PasswordRequired", 0);
		add_instance(list, object);
	}
	wmi_free(user);
}

static void put_identity(const class_schema *schema, instance_list *list, PSID sid)
{
	account_name name;
	WCHAR *text;
	class_object *object;
	if (!name_account(sid, &name) || !(object = make_object(schema, TRUE)))
		return;
	put_text(object, L"AccountName", name.user);
	put_text(object, L"ReferencedDomainName", name.domain);
	if (ConvertSidToStringSidW(sid, &text)) {
		put_text(object, L"SID", text);
		LocalFree(text);
	}
	put_number(object, L"SidLength", GetLengthSid(sid));
	put_bytes(object, L"BinaryRepresentation", sid, GetLengthSid(sid));
	add_instance(list, object);
}

static void fill_identities(const class_schema *schema, instance_list *list)
{
	PSID sid;
	if (list->wanted) {
		if (ConvertStringSidToSidW(list->wanted, &sid)) {
			put_identity(schema, list, sid);
			LocalFree(sid);
		}
		return;
	}
	TOKEN_USER *user = process_user(GetCurrentProcessId());
	if (user)
		put_identity(schema, list, user->User.Sid);
	wmi_free(user);
}

static void fill_profiles(const class_schema *schema, instance_list *list)
{
	TOKEN_USER *user = process_user(GetCurrentProcessId());
	WCHAR path[MAX_PATH], *text;
	class_object *object = user ? make_object(schema, TRUE) : NULL;
	if (object) {
		if (ConvertSidToStringSidW(user->User.Sid, &text)) {
			put_text(object, L"SID", text);
			LocalFree(text);
		}
		if (GetEnvironmentVariableW(L"USERPROFILE", path, ARRAYSIZE(path)) - 1 < ARRAYSIZE(path) - 1)
			put_text(object, L"LocalPath", path);
		put_number(object, L"Loaded", 1);
		put_number(object, L"Special", 0);
		put_number(object, L"Status", 0);
		add_instance(list, object);
	}
	wmi_free(user);
}

/* ---- the rest of the system ---- */

static void fill_page_file(const class_schema *schema, instance_list *list)
{
	MEMORYSTATUSEX status = {sizeof status};
	class_object *object;
	WCHAR name[MAX_PATH];
	if (!GlobalMemoryStatusEx(&status) || status.ullTotalPageFile <= status.ullTotalPhys || !GetWindowsDirectoryW(name, ARRAYSIZE(name)) ||
		!(object = make_object(schema, TRUE)))
		return;
	lstrcpyW(name + 2, L"\\pagefile.sys");
	const ULONGLONG whole = status.ullTotalPageFile - status.ullTotalPhys, used = status.ullTotalPageFile - status.ullAvailPageFile,
		memory = status.ullTotalPhys - status.ullAvailPhys;
	put_text(object, L"Name", name);
	put_text(object, L"Caption", name);
	put_text(object, L"Description", name);
	put_number(object, L"AllocatedBaseSize", whole >> 20);
	put_number(object, L"CurrentUsage", used > memory ? min(used - memory, whole) >> 20 : 0);
	put_number(object, L"PeakUsage", used > memory ? min(used - memory, whole) >> 20 : 0);
	put_number(object, L"TempPageFile", 0);
	add_instance(list, object);
}

static void fill_printers(const class_schema *schema, instance_list *list)
{
	const DWORD where = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
	DWORD size = 0, count = 0;
	WCHAR usual[256];
	DWORD length = ARRAYSIZE(usual);
	EnumPrintersW(where, NULL, 2, NULL, 0, &size, &count);
	PRINTER_INFO_2W *all = size ? wmi_alloc(size) : NULL;
	if (!all || !EnumPrintersW(where, NULL, 2, (BYTE *)all, size, &size, &count))
		count = 0;
	if (!GetDefaultPrinterW(usual, &length))
		usual[0] = 0;
	for (DWORD i = 0; i < count; i++) {
		const PRINTER_INFO_2W *one = &all[i];
		const BOOL far_away = (one->Attributes & PRINTER_ATTRIBUTE_NETWORK) != 0;
		class_object *object = make_object(schema, TRUE);
		if (!object)
			break;
		put_text(object, L"DeviceID", one->pPrinterName);
		put_text(object, L"Name", one->pPrinterName);
		put_text(object, L"Caption", one->pPrinterName);
		put_text(object, L"DriverName", one->pDriverName);
		put_text(object, L"PortName", one->pPortName);
		put_text(object, L"Location", one->pLocation);
		put_text(object, L"Comment", one->pComment);
		put_text(object, L"ShareName", one->pShareName);
		put_text(object, L"PrintProcessor", one->pPrintProcessor);
		put_number(object, L"Attributes", one->Attributes);
		put_number(object, L"Default", same_text(one->pPrinterName, usual));
		put_number(object, L"Local", !far_away);
		put_number(object, L"Network", far_away);
		put_number(object, L"Shared", (one->Attributes & PRINTER_ATTRIBUTE_SHARED) != 0);
		put_number(object, L"WorkOffline", (one->Attributes & PRINTER_ATTRIBUTE_WORK_OFFLINE) != 0);
		put_number(object, L"PrinterState", one->Status);
		/* Printing or waiting for something to print. */
		put_number(object, L"PrinterStatus", one->Status & PRINTER_STATUS_PRINTING ? 4 : 3);
		put_number(object, L"HorizontalResolution", one->pDevMode && one->pDevMode->dmPrintQuality > 0 ? one->pDevMode->dmPrintQuality : 600);
		put_number(object, L"VerticalResolution", one->pDevMode && one->pDevMode->dmYResolution > 0 ? one->pDevMode->dmYResolution : 600);
		add_instance(list, object);
	}
	wmi_free(all);
}

/* No update was installed by itself: what they bring is part of the system Raven describes. */
static void fill_nothing(const class_schema *schema, instance_list *list)
{
}

static void fill_clock(const class_schema *schema, instance_list *list)
{
	class_object *object = make_object(schema, TRUE);
	SYSTEMTIME now;
	if (!object)
		return;
	if (same_text(schema->name, L"Win32_UTCTime"))
		GetSystemTime(&now);
	else
		GetLocalTime(&now);
	put_number(object, L"Year", now.wYear);
	put_number(object, L"Month", now.wMonth);
	put_number(object, L"Quarter", (now.wMonth + 2) / 3);
	put_number(object, L"Day", now.wDay);
	put_number(object, L"DayOfWeek", now.wDayOfWeek);
	/* Weeks begin on Sunday, and the first one may be short. */
	put_number(object, L"WeekInMonth", (now.wDay + 6 + (now.wDayOfWeek + 35 - now.wDay + 1) % 7) / 7);
	put_number(object, L"Hour", now.wHour);
	put_number(object, L"Minute", now.wMinute);
	put_number(object, L"Second", now.wSecond);
	add_instance(list, object);
}

static void fill_time_zone(const class_schema *schema, instance_list *list)
{
	class_object *object = make_object(schema, TRUE);
	TIME_ZONE_INFORMATION zone;
	if (!object)
		return;
	GetTimeZoneInformation(&zone);
	put_text(object, L"StandardName", zone.StandardName);
	put_text(object, L"DaylightName", zone.DaylightName);
	put_text(object, L"Caption", zone.StandardName);
	put_text(object, L"Description", zone.StandardName);
	/* The class counts from UTC, the function to it. */
	put_number(object, L"Bias", (ULONGLONG)(LONGLONG)-zone.Bias);
	put_number(object, L"StandardBias", (ULONGLONG)(LONGLONG)zone.StandardBias);
	put_number(object, L"DaylightBias", (ULONGLONG)(LONGLONG)zone.DaylightBias);
	add_instance(list, object);
}

/* The texts of a key by name, handed one after another to a function that makes an instance of each. */
typedef void (*text_receiver)(const class_schema *schema, instance_list *list, const WCHAR *name, const WCHAR *value, const WCHAR *where, const WCHAR *user);

static void read_texts(HKEY root, const WCHAR *key, REGSAM view, text_receiver receiver, const class_schema *schema, instance_list *list, const WCHAR *where,
	const WCHAR *user)
{
	enum { LONGEST = 32768 };
	WCHAR name[256], *value = wmi_alloc(LONGEST * sizeof(*value));
	HKEY opened;
	if (value && !RegOpenKeyExW(root, key, 0, KEY_READ | view, &opened)) {
		for (DWORD i = 0;; i++) {
			DWORD length = ARRAYSIZE(name), size = (LONGEST - 1) * sizeof(*value), kind;
			const LONG status = RegEnumValueW(opened, i, name, &length, NULL, &kind, (BYTE *)value, &size);
			if (status && status != ERROR_MORE_DATA)
				break;
			if (status || (kind != REG_SZ && kind != REG_EXPAND_SZ))
				continue;
			value[size / sizeof(*value)] = 0;
			receiver(schema, list, name, value, where, user);
		}
		RegCloseKey(opened);
	}
	wmi_free(value);
}

static void add_variable(const class_schema *schema, instance_list *list, const WCHAR *name, const WCHAR *value, const WCHAR *where, const WCHAR *user)
{
	class_object *object = make_object(schema, TRUE);
	WCHAR title[600];
	if (!object)
		return;
	wsprintfW(title, L"%s\\%s", user, name);
	put_text(object, L"Caption", title);
	put_text(object, L"Description", title);
	put_text(object, L"Name", name);
	put_text(object, L"UserName", user);
	put_text(object, L"VariableValue", value);
	put_text(object, L"Status", L"OK");
	put_number(object, L"SystemVariable", same_text(user, L"<SYSTEM>"));
	add_instance(list, object);
}

static void own_name(WCHAR *text)
{
	TOKEN_USER *user = process_user(GetCurrentProcessId());
	account_name name;
	text[0] = 0;
	if (user && name_account(user->User.Sid, &name))
		wsprintfW(text, L"%.127s\\%.127s", name.domain, name.user);
	wmi_free(user);
}

static void fill_environment(const class_schema *schema, instance_list *list)
{
	WCHAR user[260];
	own_name(user);
	read_texts(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", 0, add_variable, schema, list, NULL, L"<SYSTEM>");
	read_texts(HKEY_CURRENT_USER, L"Environment", 0, add_variable, schema, list, NULL, user);
}

static void add_startup(const class_schema *schema, instance_list *list, const WCHAR *name, const WCHAR *value, const WCHAR *where, const WCHAR *user)
{
	class_object *object = make_object(schema, TRUE);
	if (!object)
		return;
	put_text(object, L"Name", name);
	put_text(object, L"Caption", name);
	put_text(object, L"Description", name);
	put_text(object, L"Command", value);
	put_text(object, L"Location", where);
	put_text(object, L"User", user);
	add_instance(list, object);
}

static void read_startup_folder(const class_schema *schema, instance_list *list, HKEY root, const WCHAR *value, const WCHAR *where, const WCHAR *user)
{
	WCHAR folder[MAX_PATH], pattern[MAX_PATH + 2], name[MAX_PATH];
	WIN32_FIND_DATAW found;
	registry_text(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders", value, folder, ARRAYSIZE(folder));
	if (!folder[0])
		return;
	wsprintfW(pattern, L"%s\\*", folder);
	const HANDLE search = FindFirstFileW(pattern, &found);
	if (search == INVALID_HANDLE_VALUE)
		return;
	do {
		if (found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN))
			continue;
		lstrcpyW(name, found.cFileName);
		for (int i = lstrlenW(name); i > 0; i--)
			if (name[i] == '.') {
				name[i] = 0;
				break;
			}
		add_startup(schema, list, name, found.cFileName, where, user);
	} while (FindNextFileW(search, &found));
	FindClose(search);
}

static void fill_startup(const class_schema *schema, instance_list *list)
{
	static const WCHAR run[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run";
	WCHAR user[260];
	SYSTEM_INFO info;
	own_name(user);
	GetNativeSystemInfo(&info);
	read_texts(HKEY_LOCAL_MACHINE, run, KEY_WOW64_64KEY, add_startup, schema, list, L"HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"Public");
	if (info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64)
		read_texts(HKEY_LOCAL_MACHINE, run, KEY_WOW64_32KEY, add_startup, schema, list, L"HKLM\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run", L"Public");
	read_texts(HKEY_CURRENT_USER, run, 0, add_startup, schema, list, L"HKU\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", user);
	read_startup_folder(schema, list, HKEY_LOCAL_MACHINE, L"Common Startup", L"Common Startup", L"Public");
	read_startup_folder(schema, list, HKEY_CURRENT_USER, L"Startup", L"Startup", user);
}

/* ---- installed products ---- */

/* The installer is loaded by the queries that ask for it alone, as it is large and most never do. */
typedef struct installer {
	HMODULE library;
	UINT (WINAPI *list)(DWORD, WCHAR *);
	UINT (WINAPI *ask)(const WCHAR *, const WCHAR *, WCHAR *, DWORD *);
	INSTALLSTATE (WINAPI *state)(const WCHAR *);
	UINT (WINAPI *configure)(const WCHAR *, int, INSTALLSTATE, const WCHAR *);
	INSTALLUILEVEL (WINAPI *quiet)(INSTALLUILEVEL, HWND *);
} installer;

static BOOL load_installer(installer *msi)
{
	msi->library = LoadLibraryW(L"msi.dll");
	if (!msi->library)
		return FALSE;
	msi->list = (void *)GetProcAddress(msi->library, "MsiEnumProductsW");
	msi->ask = (void *)GetProcAddress(msi->library, "MsiGetProductInfoW");
	msi->state = (void *)GetProcAddress(msi->library, "MsiQueryProductStateW");
	msi->configure = (void *)GetProcAddress(msi->library, "MsiConfigureProductExW");
	msi->quiet = (void *)GetProcAddress(msi->library, "MsiSetInternalUI");
	if (msi->list && msi->ask && msi->state && msi->configure && msi->quiet)
		return TRUE;
	FreeLibrary(msi->library);
	return FALSE;
}

static void fill_products(const class_schema *schema, instance_list *list)
{
	static const struct { const WCHAR *name, *asked; } texts[] = {
		{L"Name", L"" INSTALLPROPERTY_INSTALLEDPRODUCTNAME}, {L"Caption", L"" INSTALLPROPERTY_INSTALLEDPRODUCTNAME}, {L"Description", L"" INSTALLPROPERTY_INSTALLEDPRODUCTNAME},
		{L"Version", L"" INSTALLPROPERTY_VERSIONSTRING}, {L"Vendor", L"" INSTALLPROPERTY_PUBLISHER}, {L"InstallDate", L"" INSTALLPROPERTY_INSTALLDATE},
		{L"InstallLocation", L"" INSTALLPROPERTY_INSTALLLOCATION}, {L"InstallSource", L"" INSTALLPROPERTY_INSTALLSOURCE}, {L"LocalPackage", L"" INSTALLPROPERTY_LOCALPACKAGE},
		{L"PackageCode", L"" INSTALLPROPERTY_PACKAGECODE}, {L"PackageName", L"" INSTALLPROPERTY_PACKAGENAME}, {L"Language", L"" INSTALLPROPERTY_LANGUAGE},
		{L"ProductID", L"" INSTALLPROPERTY_PRODUCTID}, {L"RegCompany", L"" INSTALLPROPERTY_REGCOMPANY}, {L"RegOwner", L"" INSTALLPROPERTY_REGOWNER},
		{L"HelpLink", L"" INSTALLPROPERTY_HELPLINK}, {L"URLInfoAbout", L"" INSTALLPROPERTY_URLINFOABOUT}, {L"URLUpdateInfo", L"" INSTALLPROPERTY_URLUPDATEINFO},
	};
	installer msi;
	WCHAR code[39], text[1024];
	if (!load_installer(&msi))
		return;
	for (DWORD i = 0; !msi.list(i, code); i++) {
		class_object *object;
		if ((list->wanted && !same_text(list->wanted, code)) || !(object = make_object(schema, TRUE)))
			continue;
		put_text(object, L"IdentifyingNumber", code);
		put_number(object, L"InstallState", (ULONGLONG)(LONGLONG)msi.state(code));
		for (ULONG t = 0; t < ARRAYSIZE(texts); t++) {
			DWORD size = ARRAYSIZE(text);
			if (!msi.ask(code, texts[t].asked, text, &size))
				put_text(object, texts[t].name, text);
		}
		add_instance(list, object);
	}
	FreeLibrary(msi.library);
}

static HRESULT uninstall_product(const class_object *target, const class_object *in, class_object *out)
{
	const WCHAR *code = text_of(target, L"IdentifyingNumber");
	installer msi;
	if (!code || !load_installer(&msi))
		return answer(out, ERROR_INSTALL_SERVICE_FAILURE);
	/* Nobody may be there to answer a window. */
	const INSTALLUILEVEL before = msi.quiet(INSTALLUILEVEL_NONE, NULL);
	const UINT status = msi.configure(code, INSTALLLEVEL_DEFAULT, INSTALLSTATE_ABSENT, NULL);
	msi.quiet(before, NULL);
	FreeLibrary(msi.library);
	return answer(out, status);
}

static const class_method product_methods[] = {{L"Uninstall", NULL, &result, FALSE, uninstall_product}};

/* The machine was never measured. */
static void fill_assessment(const class_schema *schema, instance_list *list)
{
	class_object *object = make_object(schema, TRUE);
	if (!object)
		return;
	put_text(object, L"TimeTaken", L"MostRecentAssessment");
	put_number(object, L"WinSATAssessmentState", 3);
	for (ULONG i = 0; i < schema->count; i++)
		if (schema->properties[i].type == CIM_REAL32)
			put_number(object, schema->properties[i].name, 0);
	add_instance(list, object);
}

static void fill_licence(const class_schema *schema, instance_list *list)
{
	class_object *object = make_object(schema, TRUE);
	WCHAR name[128];
	if (!object)
		return;
	registry_text(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName", name, ARRAYSIZE(name));
	put_text(object, L"Name", name);
	/* The application that stands for Windows itself; Raven has no license of it. */
	put_text(object, L"ApplicationId", L"55c92734-d682-4d71-983e-d6ec3f16059f");
	put_text(object, L"ID", L"55c92734-d682-4d71-983e-d6ec3f16059f");
	put_number(object, L"LicenseIsAddon", 0);
	put_number(object, L"LicenseStatus", 0);
	add_instance(list, object);
}

static const class_schema schemas[] = {
	{L"Win32_Service", PROPERTIES(service), fill_services, PROPERTIES(service_methods)},
	{L"Win32_SystemDriver", PROPERTIES(service), fill_services, PROPERTIES(service_methods)},
	{L"Win32_ProcessStartup", PROPERTIES(process_startup), fill_nothing},
	{L"Win32_UserAccount", PROPERTIES(account), fill_accounts},
	{L"Win32_SID", PROPERTIES(identity), fill_identities},
	{L"Win32_UserProfile", PROPERTIES(profile), fill_profiles},
	{L"Win32_PageFileUsage", PROPERTIES(page_file), fill_page_file},
	{L"Win32_Printer", PROPERTIES(printer), fill_printers},
	{L"Win32_QuickFixEngineering", PROPERTIES(hot_fix), fill_nothing},
	{L"Win32_LocalTime", PROPERTIES(clock), fill_clock},
	{L"Win32_UTCTime", PROPERTIES(clock), fill_clock},
	{L"Win32_TimeZone", PROPERTIES(time_zone), fill_time_zone},
	{L"Win32_Environment", PROPERTIES(environment), fill_environment},
	{L"Win32_StartupCommand", PROPERTIES(startup), fill_startup},
	{L"Win32_Product", PROPERTIES(product), fill_products, PROPERTIES(product_methods)},
	{L"Win32_WinSAT", PROPERTIES(assessment), fill_assessment},
	{L"SoftwareLicensingProduct", PROPERTIES(licence), fill_licence},
	{L"AntiVirusProduct", PROPERTIES(protection), fill_nothing, .space = L"SecurityCenter2"},
	{L"FirewallProduct", PROPERTIES(protection), fill_nothing, .space = L"SecurityCenter2"},
	{L"AntiSpywareProduct", PROPERTIES(protection), fill_nothing, .space = L"SecurityCenter2"},
};
const schema_table software_classes = {PROPERTIES(schemas)};
