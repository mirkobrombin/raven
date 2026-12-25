/* wmic.exe: WMIC [/switches] alias [WHERE condition] [GET properties [/VALUE | /FORMAT:LIST | CSV]] and WMIC PATH class ..., and PROCESS CALL CREATE, over
   the objects of WMI. */

#define COBJMACROS
#include "tool.h"
#include <initguid.h>
#include <wbemcli.h>

static const struct {
	const WCHAR *alias, *class;
} aliases[] = {{L"OS", L"Win32_OperatingSystem"}, {L"CPU", L"Win32_Processor"}, {L"COMPUTERSYSTEM", L"Win32_ComputerSystem"}, {L"CSPRODUCT", L"Win32_ComputerSystemProduct"},
	{L"PROCESS", L"Win32_Process"}, {L"BIOS", L"Win32_BIOS"}, {L"BASEBOARD", L"Win32_BaseBoard"}, {L"DISKDRIVE", L"Win32_DiskDrive"},
	{L"LOGICALDISK", L"Win32_LogicalDisk"}, {L"SERVICE", L"Win32_Service"}, {L"NIC", L"Win32_NetworkAdapter"}, {L"NICCONFIG", L"Win32_NetworkAdapterConfiguration"},
	{L"MEMORYCHIP", L"Win32_PhysicalMemory"}, {L"PRODUCT", L"Win32_Product"}, {L"QFE", L"Win32_QuickFixEngineering"}, {L"USERACCOUNT", L"Win32_UserAccount"},
	{L"DATAFILE", L"CIM_DataFile"}, {L"PRINTER", L"Win32_Printer"}, {L"SOUNDDEV", L"Win32_SoundDevice"}, {L"STARTUP", L"Win32_StartupCommand"},
	{L"TIMEZONE", L"Win32_TimeZone"}, {L"VOLUME", L"Win32_Volume"}, {L"DESKTOPMONITOR", L"Win32_DesktopMonitor"}, {L"ENVIRONMENT", L"Win32_Environment"}};

static IWbemServices *services;

static void __attribute__((noreturn)) fail(const WCHAR *message)
{
	complain(message);
	complain(L"\r\n");
	ExitProcess(1);
	__builtin_unreachable();
}

static void open_services(void)
{
	IWbemLocator *locator;
	if (FAILED(CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&locator)) ||
		FAILED(IWbemLocator_ConnectServer(locator, SysAllocString(L"ROOT\\CIMV2"), NULL, NULL, NULL, 0, NULL, NULL, &services)))
		fail(L"ERROR:\r\nDescription = The management service did not answer.");
}

static void put_value(struct Text *text, VARIANT *value)
{
	VARIANT made;
	if (V_ISARRAY(value)) {
		LONG low = 0, high = -1;
		SAFEARRAY *const all = value->parray;
		SafeArrayGetLBound(all, 1, &low);
		SafeArrayGetUBound(all, 1, &high);
		text_char(text, L'{');
		for (LONG at = low; at <= high; ++at) {
			VARIANT one;
			VariantInit(&one);
			one.vt = value->vt & ~VT_ARRAY;
			if (one.vt == VT_VARIANT)
				SafeArrayGetElement(all, &at, &one);
			else
				SafeArrayGetElement(all, &at, &one.byref);
			text_put(text, at > low ? L"," : L"");
			put_value(text, &one);
			VariantClear(&one);
		}
		text_char(text, L'}');
		return;
	}
	if (value->vt == VT_NULL || value->vt == VT_EMPTY)
		return;
	if (value->vt == VT_BOOL) {
		text_put(text, value->boolVal ? L"TRUE" : L"FALSE");
		return;
	}
	VariantInit(&made);
	if (SUCCEEDED(VariantChangeType(&made, value, 0, VT_BSTR)))
		text_put(text, made.bstrVal);
	VariantClear(&made);
}

/* "Caption, Version" as a list, every name standing alone. */
static WCHAR **names_of(const WCHAR *given, DWORD *count)
{
	WCHAR **const made = allocate(128 * sizeof *made);
	*count = 0;
	while (*given && *count < 128) {
		DWORD size = 0;
		while (*given == L',' || blank(*given))
			++given;
		while (given[size] && given[size] != L',' && !blank(given[size]))
			++size;
		if (size)
			made[(*count)++] = duplicate(given, size);
		given += size;
	}
	return made;
}

/* The names of a class in the order of the alphabet, as WMIC shows them when it is asked for all. */
static WCHAR **all_names(IWbemClassObject *object, DWORD *count)
{
	WCHAR **const made = allocate(256 * sizeof *made);
	BSTR name;
	*count = 0;
	IWbemClassObject_BeginEnumeration(object, WBEM_FLAG_NONSYSTEM_ONLY);
	while (*count < 256 && IWbemClassObject_Next(object, 0, &name, NULL, NULL, NULL) == S_OK) {
		DWORD at = (*count)++;
		for (; at && compare_folded(made[at - 1], name) > 0; --at)
			made[at] = made[at - 1];
		made[at] = name;
	}
	IWbemClassObject_EndEnumeration(object);
	return made;
}

/* Columns as wide as their longest value, with the names at their heads. */
static void put_table(struct Text *text, WCHAR ***rows, DWORD row_count, WCHAR **names, DWORD count)
{
	DWORD *const widths = allocate((count + 1) * sizeof *widths);
	for (DWORD column = 0; column < count; ++column) {
		widths[column] = length(names[column]);
		for (DWORD row = 0; row < row_count; ++row)
			widths[column] = max(widths[column], length(rows[row][column]));
	}
	for (DWORD row = 0; row <= row_count; ++row) {
		for (DWORD column = 0; column < count; ++column)
			put_field(text, row ? rows[row - 1][column] : names[column], widths[column] + 2, TRUE);
		text_put(text, L"\r\n");
	}
	text_put(text, L"\r\n");
}

static void put_list(struct Text *text, WCHAR ***rows, DWORD row_count, WCHAR **names, DWORD count)
{
	for (DWORD row = 0; row < row_count; ++row) {
		text_put(text, L"\r\n\r\n");
		for (DWORD column = 0; column < count; ++column) {
			text_put(text, names[column]);
			text_char(text, L'=');
			text_put(text, rows[row][column]);
			text_put(text, L"\r\n");
		}
	}
	text_put(text, L"\r\n\r\n");
}

static void put_commas(struct Text *text, WCHAR ***rows, DWORD row_count, WCHAR **names, DWORD count)
{
	WCHAR machine[MAX_COMPUTERNAME_LENGTH + 1] = L"";
	DWORD size = sizeof machine / sizeof machine[0];
	GetComputerNameW(machine, &size);
	text_put(text, L"\r\n");
	for (DWORD row = 0; row <= row_count; ++row) {
		text_put(text, row ? machine : L"Node");
		for (DWORD column = 0; column < count; ++column) {
			text_char(text, L',');
			text_put(text, row ? rows[row - 1][column] : names[column]);
		}
		text_put(text, L"\r\n");
	}
}

static void get(const WCHAR *class, const WCHAR *condition, const WCHAR *properties, const WCHAR *format)
{
	struct Text query = {0}, text = {0};
	IEnumWbemClassObject *all;
	IWbemClassObject *one;
	WCHAR ***rows = allocate(4096 * sizeof *rows), **names = NULL;
	DWORD row_count = 0, count = 0;
	ULONG got;
	text_put(&query, L"SELECT * FROM ");
	text_put(&query, class);
	if (condition) {
		text_put(&query, L" WHERE ");
		text_put(&query, condition);
	}
	if (FAILED(IWbemServices_ExecQuery(services, SysAllocString(L"WQL"), SysAllocString(query.data), WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &all)))
		fail(L"Node - \r\nERROR:\r\nDescription = Invalid query");
	if (properties)
		names = names_of(properties, &count);
	while (row_count < 4096) {
		const HRESULT status = IEnumWbemClassObject_Next(all, WBEM_INFINITE, 1, &one, &got);
		if (FAILED(status))
			fail(status == (HRESULT)WBEM_E_INVALID_CLASS ? L"Node - \r\nERROR:\r\nDescription = Invalid class " : L"Node - \r\nERROR:\r\nDescription = Invalid query");
		if (status != S_OK || !got)
			break;
		if (!names)
			names = all_names(one, &count);
		rows[row_count] = allocate((count + 1) * sizeof **rows);
		for (DWORD column = 0; column < count; ++column) {
			struct Text cell = {0};
			VARIANT value;
			VariantInit(&value);
			if (SUCCEEDED(IWbemClassObject_Get(one, names[column], 0, &value, NULL, NULL)))
				put_value(&cell, &value);
			else if (properties)
				fail(L"Node - \r\nERROR:\r\nDescription = Invalid query");
			VariantClear(&value);
			rows[row_count][column] = text_take(&cell);
		}
		++row_count;
		IWbemClassObject_Release(one);
	}
	if (!row_count) {
		complain(L"No Instance(s) Available.\r\n");
		ExitProcess(0);
	}
	if (format && starts(format, L"CSV"))
		put_commas(&text, rows, row_count, names, count);
	else if (format && (starts(format, L"LIST") || starts(format, L"VALUE")))
		put_list(&text, rows, row_count, names, count);
	else
		put_table(&text, rows, row_count, names, count);
	say_text(&text);
	ExitProcess(0);
}

/* PROCESS CALL CREATE "line" and PROCESS ... DELETE, which are what batch files do with it. */
static void create_process(WCHAR *line)
{
	STARTUPINFOW about = {sizeof about};
	PROCESS_INFORMATION made;
	struct Text text = {0};
	const BOOL done = CreateProcessW(NULL, line, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &about, &made);
	text_put(&text, L"Executing (Win32_Process)->Create()\r\nMethod execution successful.\r\nOut Parameters:\r\ninstance of __PARAMETERS\r\n{\r\n");
	if (done) {
		text_put(&text, L"\tProcessId = ");
		put_number(&text, made.dwProcessId, FALSE);
		text_put(&text, L";\r\n");
	}
	text_put(&text, L"\tReturnValue = ");
	put_number(&text, done ? 0 : GetLastError() == ERROR_ACCESS_DENIED ? 2 : 9, FALSE);
	text_put(&text, L";\r\n};\r\n\r\n");
	say_text(&text);
	ExitProcess(0);
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	const WCHAR *class = NULL, *condition = NULL, *format = NULL;
	struct Text properties = {0};
	DWORD at = 0;
	start_tool();
	read_arguments(&arguments);
	while (at < arguments.count && arguments.items[at][0] == L'/')
		++at;
	if (at == arguments.count) {
		say(L"[global switches] <command>\r\n\r\nWMIC ALIAS | PATH class [WHERE condition] [GET properties [/VALUE | /FORMAT:LIST | /FORMAT:CSV]]\r\n");
		ExitProcess(0);
	}
	if (equal(arguments.items[at], L"PATH") && at + 1 < arguments.count) {
		class = arguments.items[at + 1];
		at += 2;
	} else {
		for (DWORD index = 0; index < sizeof aliases / sizeof aliases[0]; ++index)
			if (equal(arguments.items[at], aliases[index].alias))
				class = aliases[index].class;
		if (!class) {
			complain(arguments.items[at]);
			fail(L" - Alias not found.");
		}
		++at;
	}
	if (equal(class, L"Win32_Process") && at + 2 < arguments.count && equal(arguments.items[at], L"CALL") && equal(arguments.items[at + 1], L"CREATE"))
		create_process(arguments.items[at + 2]);
	if (at + 1 < arguments.count && equal(arguments.items[at], L"WHERE")) {
		condition = arguments.items[at + 1];
		/* The condition may stand in brackets. */
		if (condition[0] == L'(' && condition[length(condition) - 1] == L')')
			condition = duplicate(condition + 1, length(condition) - 2);
		at += 2;
	}
	if (at < arguments.count && equal(arguments.items[at], L"LIST"))
		++at;
	else if (at < arguments.count && equal(arguments.items[at], L"GET")) {
		for (++at; at < arguments.count && arguments.items[at][0] != L'/'; ++at) {
			text_put(&properties, arguments.items[at]);
			text_char(&properties, L' ');
		}
	}
	for (; at < arguments.count; ++at)
		if (switch_is(arguments.items[at], L"/VALUE"))
			format = L"VALUE";
		else if (starts(arguments.items[at], L"/FORMAT:"))
			format = arguments.items[at] + 8;
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	open_services();
	get(class, condition, properties.size ? properties.data : NULL, format);
	return 0;
}
