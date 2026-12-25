/* sc.exe: SC [\\server] command [service] [option= value]... It queries, makes, changes, starts and stops services through the service manager, as SC's
   help describes. Its exit code is the system's error, 0 on success, which setups look at. */

#include "tool.h"
#include <winsvc.h>

static SC_HANDLE manager;

typedef struct {
	DWORD value;
	const WCHAR *name, *option;
} word;

static const word kinds[] = {{SERVICE_WIN32_OWN_PROCESS, L"WIN32_OWN_PROCESS", L"own"}, {SERVICE_WIN32_SHARE_PROCESS, L"WIN32_SHARE_PROCESS", L"share"},
	{SERVICE_KERNEL_DRIVER, L"KERNEL_DRIVER", L"kernel"}, {SERVICE_FILE_SYSTEM_DRIVER, L"FILE_SYSTEM_DRIVER", L"filesys"},
	{SERVICE_RECOGNIZER_DRIVER, L"RECOGNIZER_DRIVER", L"rec"}, {SERVICE_ADAPTER, L"ADAPTER", L"adapt"},
	{SERVICE_WIN32_OWN_PROCESS | SERVICE_INTERACTIVE_PROCESS, L"WIN32_OWN_PROCESS (interactive)", L"interact"}, {0, NULL, NULL}};
static const word beginnings[] = {{SERVICE_BOOT_START, L"BOOT_START", L"boot"}, {SERVICE_SYSTEM_START, L"SYSTEM_START", L"system"},
	{SERVICE_AUTO_START, L"AUTO_START", L"auto"}, {SERVICE_DEMAND_START, L"DEMAND_START", L"demand"}, {SERVICE_DISABLED, L"DISABLED", L"disabled"},
	{SERVICE_AUTO_START, L"AUTO_START", L"delayed-auto"}, {0, NULL, NULL}};
static const word severities[] = {{SERVICE_ERROR_IGNORE, L"IGNORE", L"ignore"}, {SERVICE_ERROR_NORMAL, L"NORMAL", L"normal"},
	{SERVICE_ERROR_SEVERE, L"SEVERE", L"severe"}, {SERVICE_ERROR_CRITICAL, L"CRITICAL", L"critical"}, {0, NULL, NULL}};
static const word states[] = {{SERVICE_STOPPED, L"STOPPED", L""}, {SERVICE_START_PENDING, L"START_PENDING", L""},
	{SERVICE_STOP_PENDING, L"STOP_PENDING", L""}, {SERVICE_RUNNING, L"RUNNING", L""}, {SERVICE_CONTINUE_PENDING, L"CONTINUE_PENDING", L""},
	{SERVICE_PAUSE_PENDING, L"PAUSE_PENDING", L""}, {SERVICE_PAUSED, L"PAUSED", L""}, {0, NULL, NULL}};

static const WCHAR *name_of(const word *table, DWORD value)
{
	for (; table->name; ++table)
		if (table->value == value)
			return table->name;
	return L"";
}

static void __attribute__((noreturn)) leave(const WCHAR *call, DWORD error)
{
	struct Text text = {0};
	WCHAR *said = NULL;
	text_put(&text, L"[SC] ");
	text_put(&text, call);
	if (!error) {
		text_put(&text, L" SUCCESS\r\n");
	} else {
		text_put(&text, L" FAILED ");
		put_number(&text, error, FALSE);
		text_put(&text, L":\r\n\r\n");
		if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, (WCHAR *)&said, 0, NULL))
			text_put(&text, said);
		text_put(&text, L"\r\n");
	}
	say_text(&text);
	ExitProcess(error);
	__builtin_unreachable();
}

static SC_HANDLE open_service(const WCHAR *name, DWORD access)
{
	const SC_HANDLE service = OpenServiceW(manager, name, access);
	if (!service)
		leave(L"OpenService", GetLastError());
	return service;
}

static void put_row(struct Text *text, const WCHAR *label, const WCHAR *value)
{
	text_put(text, L"        ");
	put_field(text, label, 18, TRUE);
	text_put(text, L" : ");
	text_put(text, value);
	text_put(text, L"\r\n");
}

static void put_number_row(struct Text *text, const WCHAR *label, DWORD value, int base, const WCHAR *name)
{
	struct Text made = {0};
	if (base == 16)
		put_hex(&made, value, 0, TRUE);
	else
		put_number(&made, value, FALSE);
	if (name) {
		text_put(&made, L"  ");
		text_put(&made, name);
		text_char(&made, L' ');
	}
	put_row(text, label, made.data);
	release(made.data);
}

static void put_code_row(struct Text *text, const WCHAR *label, DWORD value)
{
	struct Text made = {0};
	put_number(&made, value, FALSE);
	text_put(&made, L"  (0x");
	put_hex(&made, value, 0, TRUE);
	text_char(&made, L')');
	put_row(text, label, made.data);
	release(made.data);
}

static void put_status(struct Text *text, const WCHAR *name, const WCHAR *shown, const SERVICE_STATUS_PROCESS *status, BOOL extended)
{
	text_put(text, L"\r\nSERVICE_NAME: ");
	text_put(text, name);
	text_put(text, L" \r\n");
	if (shown) {
		text_put(text, L"DISPLAY_NAME: ");
		text_put(text, shown);
		text_put(text, L"\r\n");
	}
	put_number_row(text, L"TYPE", status->dwServiceType, 16, name_of(kinds, status->dwServiceType));
	put_number_row(text, L"STATE", status->dwCurrentState, 10, name_of(states, status->dwCurrentState));
	text_put(text, L"                                ");
	text_put(text, status->dwControlsAccepted & SERVICE_ACCEPT_STOP ? L"(STOPPABLE, " : L"(NOT_STOPPABLE, ");
	text_put(text, status->dwControlsAccepted & SERVICE_ACCEPT_PAUSE_CONTINUE ? L"PAUSABLE, " : L"NOT_PAUSABLE, ");
	text_put(text, status->dwControlsAccepted & SERVICE_ACCEPT_SHUTDOWN ? L"ACCEPTS_SHUTDOWN)\r\n" : L"IGNORES_SHUTDOWN)\r\n");
	put_code_row(text, L"WIN32_EXIT_CODE", status->dwWin32ExitCode);
	put_code_row(text, L"SERVICE_EXIT_CODE", status->dwServiceSpecificExitCode);
	put_number_row(text, L"CHECKPOINT", status->dwCheckPoint, 10, NULL);
	put_number_row(text, L"WAIT_HINT", status->dwWaitHint, 10, NULL);
	if (extended) {
		put_number_row(text, L"PID", status->dwProcessId, 10, NULL);
		put_row(text, L"FLAGS", status->dwServiceFlags ? L"RUNS_IN_SYSTEM_PROCESS" : L"");
	}
}

/* What the service is doing now, which ends the program. */
static void show_status(SC_HANDLE service, const WCHAR *name, BOOL extended)
{
	SERVICE_STATUS_PROCESS status;
	struct Text text = {0};
	DWORD size;
	if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof status, &size))
		leave(L"QueryServiceStatus", GetLastError());
	put_status(&text, name, NULL, &status, extended);
	say_text(&text);
	ExitProcess(0);
}

/* The value after "option=", which stands by itself or right after the sign. */
static const WCHAR *option(const struct Arguments *arguments, const WCHAR *name)
{
	const DWORD size = length(name);
	for (DWORD index = 0; index < arguments->count; ++index)
		if (starts(arguments->items[index], name) && arguments->items[index][size] == L'=') {
			if (arguments->items[index][size + 1])
				return arguments->items[index] + size + 1;
			return index + 1 < arguments->count ? arguments->items[index + 1] : L"";
		}
	return NULL;
}

static BOOL is_option(const WCHAR *argument)
{
	while (*argument && *argument != L'=')
		++argument;
	return *argument == L'=';
}

static void query(const struct Arguments *arguments, const WCHAR *name, BOOL extended)
{
	if (name && !is_option(name))
		show_status(open_service(name, SERVICE_QUERY_STATUS), name, extended);
	const WCHAR *const type = option(arguments, L"type"), *const state = option(arguments, L"state"), *const group = option(arguments, L"group");
	const DWORD kind = type && equal(type, L"driver") ? SERVICE_DRIVER : type && equal(type, L"all") ? SERVICE_WIN32 | SERVICE_DRIVER : SERVICE_WIN32,
		which = state && equal(state, L"all") ? SERVICE_STATE_ALL : state && equal(state, L"inactive") ? SERVICE_INACTIVE : SERVICE_ACTIVE;
	DWORD size = 0, count = 0, resume = 0;
	struct Text text = {0};
	EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, kind, which, NULL, 0, &size, &count, &resume, group);
	const DWORD room = size + 1024;
	BYTE *const rows = allocate(room);
	resume = 0;
	if (!EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, kind, which, rows, room, &size, &count, &resume, group))
		leave(L"EnumQueryServicesStatus", GetLastError());
	for (DWORD index = 0; index < count; ++index) {
		const ENUM_SERVICE_STATUS_PROCESSW *const row = (const ENUM_SERVICE_STATUS_PROCESSW *)rows + index;
		put_status(&text, row->lpServiceName, row->lpDisplayName, &row->ServiceStatusProcess, extended);
	}
	say_text(&text);
	ExitProcess(0);
}

static void query_configuration(const WCHAR *name)
{
	const SC_HANDLE service = open_service(name, SERVICE_QUERY_CONFIG);
	struct Text text = {0};
	DWORD size = 0;
	QueryServiceConfigW(service, NULL, 0, &size);
	const DWORD room = size + 1024;
	QUERY_SERVICE_CONFIGW *const own = allocate(room);
	if (!QueryServiceConfigW(service, own, room, &size))
		leave(L"QueryServiceConfig", GetLastError());
	text_put(&text, L"[SC] QueryServiceConfig SUCCESS\r\n\r\nSERVICE_NAME: ");
	text_put(&text, name);
	text_put(&text, L"\r\n");
	put_number_row(&text, L"TYPE", own->dwServiceType, 16, name_of(kinds, own->dwServiceType));
	put_number_row(&text, L"START_TYPE", own->dwStartType, 10, name_of(beginnings, own->dwStartType));
	put_number_row(&text, L"ERROR_CONTROL", own->dwErrorControl, 10, name_of(severities, own->dwErrorControl));
	put_row(&text, L"BINARY_PATH_NAME", own->lpBinaryPathName);
	put_row(&text, L"LOAD_ORDER_GROUP", own->lpLoadOrderGroup);
	put_number_row(&text, L"TAG", own->dwTagId, 10, NULL);
	put_row(&text, L"DISPLAY_NAME", own->lpDisplayName);
	const WCHAR *each = own->lpDependencies ? own->lpDependencies : L"";
	put_row(&text, L"DEPENDENCIES", each);
	while (*each && *(each += length(each) + 1))
		put_row(&text, L"", each);
	put_row(&text, L"SERVICE_START_NAME", own->lpServiceStartName);
	say_text(&text);
	ExitProcess(0);
}

/* A word of a table's options, SERVICE_NO_CHANGE when it is not given. */
static DWORD chosen(const struct Arguments *arguments, const WCHAR *name, const word *table)
{
	const WCHAR *const given = option(arguments, name);
	struct Text text = {0};
	if (!given)
		return SERVICE_NO_CHANGE;
	for (; table->name; ++table)
		if (equal(given, table->option))
			return table->value;
	text_put(&text, L"ERROR:  Invalid ");
	text_put(&text, name);
	text_put(&text, L"= field\r\n");
	say_text(&text);
	ExitProcess(ERROR_INVALID_PARAMETER);
	return 0;
}

/* Names parted by slashes as the list the system takes, with one zero more at its end. */
static WCHAR *dependencies(const struct Arguments *arguments)
{
	const WCHAR *const given = option(arguments, L"depend");
	if (!given)
		return NULL;
	WCHAR *const made = allocate((length(given) + 2) * sizeof(WCHAR));
	for (DWORD index = 0; given[index]; ++index)
		made[index] = given[index] == L'/' ? 0 : given[index];
	return made;
}

static void create_or_change(const struct Arguments *arguments, const WCHAR *name, BOOL create)
{
	DWORD type = chosen(arguments, L"type", kinds), start = chosen(arguments, L"start", beginnings), severity = chosen(arguments, L"error", severities), tag = 0;
	const WCHAR *const path = option(arguments, L"binPath"), *const group = option(arguments, L"group"), *const account = option(arguments, L"obj"),
		*const shown = option(arguments, L"DisplayName"), *const password = option(arguments, L"password"), *const mark = option(arguments, L"tag"),
		*const begins = option(arguments, L"start");
	DWORD *const wanted = mark && equal(mark, L"yes") ? &tag : NULL;
	WCHAR *const needs = dependencies(arguments);
	SC_HANDLE service;
	if (create && !path) {
		say(L"DESCRIPTION:\r\n        Creates a service entry in the registry and Service Database.\r\n"
			L"USAGE:\r\n        sc <server> create [service name] [binPath= ] <option1> <option2>...\r\n");
		ExitProcess(ERROR_INVALID_COMMAND_LINE);
	}
	if (create) {
		service = CreateServiceW(manager, name, shown, SERVICE_ALL_ACCESS, type == SERVICE_NO_CHANGE ? SERVICE_WIN32_OWN_PROCESS : type,
			start == SERVICE_NO_CHANGE ? SERVICE_DEMAND_START : start, severity == SERVICE_NO_CHANGE ? SERVICE_ERROR_NORMAL : severity, path, group, wanted, needs,
			account, password);
		if (!service)
			leave(L"CreateService", GetLastError());
	} else {
		service = open_service(name, SERVICE_CHANGE_CONFIG);
		if (!ChangeServiceConfigW(service, type, start, severity, path, group, wanted, needs, account, password, shown))
			leave(L"ChangeServiceConfig", GetLastError());
	}
	if (begins && start == SERVICE_AUTO_START) {
		SERVICE_DELAYED_AUTO_START_INFO later = {equal(begins, L"delayed-auto")};
		if (later.fDelayedAutostart || !create)
			ChangeServiceConfig2W(service, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &later);
	}
	leave(create ? L"CreateService" : L"ChangeServiceConfig", 0);
}

static void describe(const WCHAR *name, WCHAR *description)
{
	SERVICE_DESCRIPTIONW about = {description};
	if (!ChangeServiceConfig2W(open_service(name, SERVICE_CHANGE_CONFIG), SERVICE_CONFIG_DESCRIPTION, &about))
		leave(L"ChangeServiceConfig2", GetLastError());
	leave(L"ChangeServiceConfig2", 0);
}

static void query_description(const WCHAR *name)
{
	const SC_HANDLE service = open_service(name, SERVICE_QUERY_CONFIG);
	struct Text text = {0};
	DWORD size = 0;
	QueryServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, NULL, 0, &size);
	const DWORD room = size + 1024;
	SERVICE_DESCRIPTIONW *const about = allocate(room);
	if (!QueryServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, (BYTE *)about, room, &size))
		leave(L"QueryServiceConfig2", GetLastError());
	text_put(&text, L"[SC] QueryServiceConfig2 SUCCESS\r\n\r\nSERVICE_NAME: ");
	text_put(&text, name);
	text_put(&text, L"\r\nDESCRIPTION:  ");
	text_put(&text, about->lpDescription);
	text_put(&text, L"\r\n");
	say_text(&text);
	ExitProcess(0);
}

/* What the system does when the service fails: "restart/60000/run/1000//" pairs an action with how long it waits. */
static void set_failure(const struct Arguments *arguments, const WCHAR *name)
{
	const WCHAR *const reset = option(arguments, L"reset"), *at = option(arguments, L"actions");
	SERVICE_FAILURE_ACTIONSW about = {0};
	SC_ACTION actions[16];
	ULONGLONG number;
	about.lpRebootMsg = (WCHAR *)option(arguments, L"reboot");
	about.lpCommand = (WCHAR *)option(arguments, L"command");
	about.dwResetPeriod = !reset ? 0 : read_number(reset, &number) ? (DWORD)number : INFINITE;
	about.lpsaActions = at ? actions : NULL;
	while (at && *at && about.cActions < sizeof actions / sizeof actions[0]) {
		WCHAR *parts[2];
		for (int part = 0; part < 2; ++part) {
			DWORD size = 0;
			while (at[size] && at[size] != L'/')
				++size;
			parts[part] = duplicate(at, size);
			at += size + (at[size] == L'/');
		}
		SC_ACTION *const action = &actions[about.cActions++];
		action->Type = equal(parts[0], L"restart") ? SC_ACTION_RESTART : equal(parts[0], L"reboot") ? SC_ACTION_REBOOT :
			equal(parts[0], L"run") ? SC_ACTION_RUN_COMMAND : SC_ACTION_NONE;
		action->Delay = read_number(parts[1], &number) ? (DWORD)number : 0;
	}
	if (!ChangeServiceConfig2W(open_service(name, SERVICE_CHANGE_CONFIG | SERVICE_START), SERVICE_CONFIG_FAILURE_ACTIONS, &about))
		leave(L"ChangeServiceConfig2", GetLastError());
	leave(L"ChangeServiceConfig2", 0);
}

static void control(const WCHAR *name, DWORD code, DWORD access)
{
	const SC_HANDLE service = open_service(name, access | SERVICE_QUERY_STATUS);
	SERVICE_STATUS status;
	if (!ControlService(service, code, &status))
		leave(L"ControlService", GetLastError());
	show_status(service, name, FALSE);
}

static void show_name(const WCHAR *name, BOOL key)
{
	WCHAR found[512];
	DWORD size = sizeof found / sizeof found[0];
	struct Text text = {0};
	const WCHAR *const call = key ? L"GetServiceKeyName" : L"GetServiceDisplayName";
	if (!(key ? GetServiceKeyNameW(manager, name, found, &size) : GetServiceDisplayNameW(manager, name, found, &size)))
		leave(call, GetLastError());
	text_put(&text, L"[SC] ");
	text_put(&text, call);
	text_put(&text, L" SUCCESS\r\nName = ");
	text_put(&text, found);
	text_put(&text, L"\r\n");
	say_text(&text);
	ExitProcess(0);
}

static void start(const WCHAR *name, WCHAR **given, DWORD count)
{
	const SC_HANDLE service = open_service(name, SERVICE_START | SERVICE_QUERY_STATUS);
	if (!StartServiceW(service, count, (const WCHAR **)given))
		leave(L"StartService", GetLastError());
	show_status(service, name, TRUE);
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	DWORD at = 0;
	const WCHAR *server = NULL;
	ULONGLONG code = 0;
	start_tool();
	read_arguments(&arguments);
	if (arguments.count && starts(arguments.items[0], L"\\\\"))
		server = arguments.items[at++];
	const WCHAR *const command = at < arguments.count ? arguments.items[at++] : L"", *const name = at < arguments.count ? arguments.items[at] : NULL;
	const BOOL listing = equal(command, L"query") || equal(command, L"queryex");
	if (!*command || equal(command, L"/?") || (!name && !listing)) {
		say(L"DESCRIPTION:\r\n        SC is a command line program used for communicating with the\r\n        Service Control Manager and services.\r\n"
			L"USAGE:\r\n        sc <server> [command] [service name] <option1> <option2>...\r\n\r\n        Commands: query, queryex, start, stop, pause, continue, "
			L"interrogate,\r\n        control, config, create, delete, description, qdescription, failure,\r\n        qc, GetDisplayName, GetKeyName\r\n");
		ExitProcess(ERROR_INVALID_COMMAND_LINE);
	}
	if (!(manager = OpenSCManagerW(server, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE | (equal(command, L"create") ? SC_MANAGER_CREATE_SERVICE : 0))))
		leave(L"OpenSCManager", GetLastError());
	if (listing)
		query(&arguments, name, equal(command, L"queryex"));
	else if (equal(command, L"qc"))
		query_configuration(name);
	else if (equal(command, L"create") || equal(command, L"config"))
		create_or_change(&arguments, name, equal(command, L"create"));
	else if (equal(command, L"description"))
		describe(name, at + 1 < arguments.count ? arguments.items[at + 1] : (WCHAR *)L"");
	else if (equal(command, L"qdescription"))
		query_description(name);
	else if (equal(command, L"failure"))
		set_failure(&arguments, name);
	else if (equal(command, L"start"))
		start(name, arguments.items + at + 1, arguments.count - at - 1);
	else if (equal(command, L"stop"))
		control(name, SERVICE_CONTROL_STOP, SERVICE_STOP);
	else if (equal(command, L"pause") || equal(command, L"continue"))
		control(name, equal(command, L"pause") ? SERVICE_CONTROL_PAUSE : SERVICE_CONTROL_CONTINUE, SERVICE_PAUSE_CONTINUE);
	else if (equal(command, L"interrogate"))
		control(name, SERVICE_CONTROL_INTERROGATE, SERVICE_INTERROGATE);
	else if (equal(command, L"GetDisplayName") || equal(command, L"GetKeyName"))
		show_name(name, equal(command, L"GetKeyName"));
	else if (equal(command, L"delete")) {
		if (!DeleteService(open_service(name, DELETE)))
			leave(L"DeleteService", GetLastError());
		leave(L"DeleteService", 0);
	} else if (equal(command, L"control")) {
		if (at + 1 >= arguments.count || !read_number(arguments.items[at + 1], &code))
			leave(L"ControlService", ERROR_INVALID_PARAMETER);
		control(name, (DWORD)code, SERVICE_USER_DEFINED_CONTROL);
	}
	say(L"*** Unrecognized Command ***\r\n");
	ExitProcess(ERROR_INVALID_COMMAND_LINE);
	return 0;
}
