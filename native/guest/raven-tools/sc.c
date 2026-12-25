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
