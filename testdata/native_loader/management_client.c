/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The parts of management instrumentation that programs drive: methods that start and end a process, the registry provider, the ties between
 * a drive and its partition, events, and what the system tells of a process. The program starts itself again as the process it manages. The
 * exit status is the line that failed. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <winternl.h>
#include <psapi.h>
#include <wbemcli.h>

#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)

static const CLSID locator_class = {0x4590f811, 0x1d3a, 0x11d0, {0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};
static const IID locator_iid = {0xdc12a687, 0x737f, 0x11cf, {0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};

static IWbemServices *space(const WCHAR *name)
{
	IWbemLocator *locator = NULL;
	IWbemServices *made = NULL;
	const BSTR path = SysAllocString(name);
	CHECK(!CoCreateInstance(&locator_class, NULL, CLSCTX_INPROC_SERVER, &locator_iid, (void **)&locator));
	CHECK(!IWbemLocator_ConnectServer(locator, path, NULL, NULL, NULL, 0, NULL, NULL, &made) && made);
	SysFreeString(path);
	IWbemLocator_Release(locator);
	return made;
}

static IWbemClassObject *get(IWbemServices *services, const WCHAR *path)
{
	IWbemClassObject *made = NULL;
	const BSTR name = SysAllocString(path);
	IWbemServices_GetObject(services, name, 0, NULL, &made, NULL);
	SysFreeString(name);
	return made;
}

static IWbemClassObject *first(IWbemServices *services, const WCHAR *statement, ULONG *total)
{
	IEnumWbemClassObject *found = NULL;
	IWbemClassObject *one = NULL, *more;
	ULONG count = 0;
	const BSTR language = SysAllocString(L"WQL"), text = SysAllocString(statement);
	*total = 0;
	if (!IWbemServices_ExecQuery(services, language, text, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &found) && found) {
		while (!IEnumWbemClassObject_Next(found, WBEM_INFINITE, 1, &more, &count) && count == 1) {
			if ((*total)++)
				IWbemClassObject_Release(more);
			else
				one = more;
		}
		IEnumWbemClassObject_Release(found);
	}
	SysFreeString(language);
	SysFreeString(text);
	return one;
}

static LONG number(IWbemClassObject *from, const WCHAR *name)
{
	VARIANT value;
	CHECK(!IWbemClassObject_Get(from, name, 0, &value, NULL, NULL) && V_VT(&value) == VT_I4);
	return V_I4(&value);
}

static BOOL says(IWbemClassObject *from, const WCHAR *name, const WCHAR *wanted)
{
	VARIANT value;
	BOOL same;
	if (IWbemClassObject_Get(from, name, 0, &value, NULL, NULL) || V_VT(&value) != VT_BSTR)
		return FALSE;
	same = !lstrcmpiW(V_BSTR(&value), wanted);
	VariantClear(&value);
	return same;
}

/* An empty set of the parameters a method takes. */
static IWbemClassObject *parameters(IWbemServices *services, const WCHAR *class_name, const WCHAR *method)
{
	IWbemClassObject *of = get(services, class_name), *takes = NULL, *made = NULL;
	CHECK(of && !IWbemClassObject_GetMethod(of, method, 0, &takes, NULL) && takes && !IWbemClassObject_SpawnInstance(takes, 0, &made));
	IWbemClassObject_Release(takes);
	IWbemClassObject_Release(of);
	return made;
}

static void put_text(IWbemClassObject *into, const WCHAR *name, const WCHAR *text)
{
	VARIANT value;
	V_VT(&value) = VT_BSTR;
	V_BSTR(&value) = SysAllocString(text);
	CHECK(!IWbemClassObject_Put(into, name, 0, &value, 0));
	VariantClear(&value);
}

static void put_number(IWbemClassObject *into, const WCHAR *name, DWORD number)
{
	VARIANT value;
	V_VT(&value) = VT_I4;
	V_I4(&value) = (LONG)number;
	CHECK(!IWbemClassObject_Put(into, name, 0, &value, 0));
}

/* Calls a method and takes the parameters along. */
static IWbemClassObject *run(IWbemServices *services, const WCHAR *path, const WCHAR *method, IWbemClassObject *in)
{
	IWbemClassObject *out = NULL;
	const BSTR object = SysAllocString(path), name = SysAllocString(method);
	CHECK(!IWbemServices_ExecMethod(services, object, name, 0, NULL, in, &out, NULL) && out);
	SysFreeString(object);
	SysFreeString(name);
	if (in)
		IWbemClassObject_Release(in);
	return out;
}

static void check_process(IWbemServices *services)
{
	WCHAR path[MAX_PATH], line[MAX_PATH + 16], text[160];
	IWbemClassObject *in = parameters(services, L"Win32_Process", L"Create"), *out, *event = NULL;
	IEnumWbemClassObject *events = NULL;
	const BSTR language = SysAllocString(L"WQL");
	BSTR wanted;
	VARIANT value;
	DWORD child, status = 0;
	HANDLE process;
	ULONG total, count = 0;
	GetModuleFileNameW(NULL, path, MAX_PATH);
	wsprintfW(line, L"\"%s\" waits", path);
	put_text(in, L"CommandLine", line);
	out = run(services, L"Win32_Process", L"Create", in);
	CHECK(!number(out, L"ReturnValue") && (child = (DWORD)number(out, L"ProcessId")));
	IWbemClassObject_Release(out);
	process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION, FALSE, child);
	CHECK(process);

	wsprintfW(text, L"SELECT * FROM Win32_Process WHERE ParentProcessId = %u", GetCurrentProcessId());
	out = first(services, text, &total);
	CHECK(out && total == 1 && (DWORD)number(out, L"ProcessId") == child && says(out, L"ExecutablePath", path));
	IWbemClassObject_Release(out);

	/* Its end is an event of its class, and the method gives the status it ends with. */
	wsprintfW(text, L"SELECT * FROM __InstanceDeletionEvent WITHIN 1 WHERE TargetInstance ISA 'Win32_Process' AND TargetInstance.ProcessId = %u", child);
	wanted = SysAllocString(text);
	CHECK(!IWbemServices_ExecNotificationQuery(services, language, wanted, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &events) && events);
	SysFreeString(wanted);
	CHECK(IEnumWbemClassObject_Next(events, 100, 1, &event, &count) == WBEM_S_TIMEDOUT && !count);
	in = parameters(services, L"Win32_Process", L"Terminate");
	put_number(in, L"Reason", 5);
	wsprintfW(text, L"Win32_Process.Handle=\"%u\"", child);
	out = run(services, text, L"Terminate", in);
	CHECK(!number(out, L"ReturnValue"));
	IWbemClassObject_Release(out);
	CHECK(!WaitForSingleObject(process, 10000) && GetExitCodeProcess(process, &status) && status == 5);
	CloseHandle(process);
	CHECK(!IEnumWbemClassObject_Next(events, 15000, 1, &event, &count) && count == 1);
	CHECK(!IWbemClassObject_Get(event, L"TargetInstance", 0, &value, NULL, NULL) && V_VT(&value) == VT_UNKNOWN);
	CHECK(!IUnknown_QueryInterface(V_UNKNOWN(&value), &IID_IWbemClassObject, (void **)&out) && (DWORD)number(out, L"ProcessId") == child);
	IWbemClassObject_Release(out);
	VariantClear(&value);
	IWbemClassObject_Release(event);
	IEnumWbemClassObject_Release(events);
	SysFreeString(language);
}

static void check_registry(IWbemServices *services)
{
	static const WCHAR place[] = L"Software\\Raven Management Test";
	const DWORD user = 0x80000001;
	IWbemClassObject *in, *out;
	WCHAR text[32];
	DWORD size = sizeof text, value = 0;
	LONG low = 0;
	BSTR *names;
	VARIANT list;
	in = parameters(services, L"StdRegProv", L"CreateKey");
	put_number(in, L"hDefKey", user);
	put_text(in, L"sSubKeyName", L"Software\\Raven Management Test\\inner");
	out = run(services, L"StdRegProv", L"CreateKey", in);
	CHECK(!number(out, L"ReturnValue"));
	IWbemClassObject_Release(out);
	in = parameters(services, L"StdRegProv", L"SetStringValue");
	put_number(in, L"hDefKey", user);
	put_text(in, L"sSubKeyName", place);
	put_text(in, L"sValueName", L"word");
	put_text(in, L"sValue", L"kept");
	out = run(services, L"StdRegProv", L"SetStringValue", in);
	CHECK(!number(out, L"ReturnValue"));
	IWbemClassObject_Release(out);
	CHECK(!RegGetValueW(HKEY_CURRENT_USER, place, L"word", RRF_RT_REG_SZ, NULL, text, &size) && !lstrcmpW(text, L"kept"));
	value = 77;
	CHECK(!RegSetKeyValueW(HKEY_CURRENT_USER, place, L"count", REG_DWORD, &value, sizeof value));
	in = parameters(services, L"StdRegProv", L"GetDWORDValue");
	put_number(in, L"hDefKey", user);
	put_text(in, L"sSubKeyName", place);
	put_text(in, L"sValueName", L"count");
	out = run(services, L"StdRegProv", L"GetDWORDValue", in);
	CHECK(!number(out, L"ReturnValue") && number(out, L"uValue") == 77);
	IWbemClassObject_Release(out);
	in = parameters(services, L"StdRegProv", L"EnumKey");
	put_number(in, L"hDefKey", user);
	put_text(in, L"sSubKeyName", place);
	out = run(services, L"StdRegProv", L"EnumKey", in);
	CHECK(!number(out, L"ReturnValue") && !IWbemClassObject_Get(out, L"sNames", 0, &list, NULL, NULL) && V_VT(&list) == (VT_ARRAY | VT_BSTR));
	CHECK(!SafeArrayGetLBound(V_ARRAY(&list), 1, &low) && !SafeArrayAccessData(V_ARRAY(&list), (void **)&names) && !lstrcmpW(names[0], L"inner"));
	SafeArrayUnaccessData(V_ARRAY(&list));
	VariantClear(&list);
	IWbemClassObject_Release(out);
	/* What is not there is told by the number Windows has for it. */
	in = parameters(services, L"StdRegProv", L"GetStringValue");
	put_number(in, L"hDefKey", user);
	put_text(in, L"sSubKeyName", place);
	put_text(in, L"sValueName", L"nothing");
	out = run(services, L"StdRegProv", L"GetStringValue", in);
	CHECK(number(out, L"ReturnValue") != 0);
	IWbemClassObject_Release(out);
	RegDeleteTreeW(HKEY_CURRENT_USER, place);
}

static void check_ties(IWbemServices *services)
{
	ULONG total;
	IWbemClassObject *one = first(services, L"SELECT * FROM Win32_LogicalDisk WHERE DeviceID = 'C:'", &total);
	CHECK(one && total == 1 && number(one, L"DriveType") == DRIVE_FIXED);
	IWbemClassObject_Release(one);
	one = first(services, L"ASSOCIATORS OF {Win32_LogicalDisk.DeviceID='C:'} WHERE AssocClass = Win32_LogicalDiskToPartition", &total);
	CHECK(one && total == 1 && says(one, L"__CLASS", L"Win32_DiskPartition"));
	IWbemClassObject_Release(one);
	one = first(services, L"REFERENCES OF {Win32_LogicalDisk.DeviceID='C:'} WHERE ResultClass = Win32_LogicalDiskToPartition", &total);
	CHECK(one && total == 1);
	IWbemClassObject_Release(one);
	one = first(services, L"SELECT Name, State FROM Win32_Service", &total);
	CHECK(one && total > 3);
	IWbemClassObject_Release(one);
	one = first(services, L"SELECT * FROM Win32_NetworkAdapterConfiguration WHERE IPEnabled = TRUE", &total);
	if (one)
		IWbemClassObject_Release(one);
	one = first(services, L"SELECT Bias FROM Win32_TimeZone", &total);
	CHECK(one && total == 1);
	IWbemClassObject_Release(one);
}

typedef NTSTATUS (WINAPI *query_process)(HANDLE, ULONG, void *, ULONG, ULONG *);

/* What the system tells about a process beyond its basic facts: the memory counters, the times, and the texts behind their string. */
static void check_details(void)
{
	const query_process query = (query_process)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
	PROCESS_MEMORY_COUNTERS_EX memory = {sizeof memory};
	KERNEL_USER_TIMES times;
	union {
		UNICODE_STRING text;
		BYTE bytes[2048];
	} said;
	ULONG size = 0, session = 99;
	DWORD own = 0;
	HANDLE debugger = (HANDLE)1;
	CHECK(GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&memory, sizeof memory));
	CHECK(memory.cb == sizeof memory && memory.WorkingSetSize && memory.PeakWorkingSetSize >= memory.WorkingSetSize && memory.PrivateUsage);
	CHECK(!query(GetCurrentProcess(), 4, &times, sizeof times, &size) && size == sizeof times && times.CreateTime.dwHighDateTime);
	CHECK(ProcessIdToSessionId(GetCurrentProcessId(), &own));
	CHECK(!query(GetCurrentProcess(), 24, &session, sizeof session, &size) && session == own);
	CHECK(query(GetCurrentProcess(), 30, &debugger, sizeof debugger, &size) == (NTSTATUS)0xc0000353 && !debugger);
	CHECK(query(GetCurrentProcess(), 60, &said, 4, &size) == (NTSTATUS)0xc0000004 && size > sizeof said.text);
	CHECK(!query(GetCurrentProcess(), 60, &said, sizeof said, &size) && !lstrcmpW(said.text.Buffer, GetCommandLineW()));
	CHECK(!query(GetCurrentProcess(), 27, &said, sizeof said, &size) && said.text.Length && said.text.Buffer[0] == L'\\');
}

void raven_entry(void)
{
	IWbemServices *services;
	const WCHAR *line = GetCommandLineW();
	const int length = lstrlenW(line);
	if (length > 6 && !lstrcmpW(line + length - 6, L" waits")) {
		Sleep(60000);
		ExitProcess(1);
	}
	check_details();
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)));
	services = space(L"root\\cimv2");
	check_ties(services);
	check_registry(services);
	check_process(services);
	IWbemServices_Release(services);
	services = space(L"\\\\.\\root\\default");
	check_registry(services);
	IWbemServices_Release(services);
	CoUninitialize();
	ExitProcess(0);
}
