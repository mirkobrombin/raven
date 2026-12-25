/* The libraries of data access: it installs a driver of its own, reads its table through the services of OLE DB and through the provider over ODBC,
 * and then runs the script beside it, which does the same with ADO. The line of the first check that failed is said. */
#define COBJMACROS
#include <windows.h>
#include <transact.h>
#define INITGUID
#define DBINITCONSTANTS
#include <oledb.h>
#include <oledberr.h>
#include <msdasc.h>
#include <msdadc.h>
#include <msdaguid.h>
#include <sql.h>
#include <odbcinst.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static WCHAR folder[MAX_PATH];

static int install_driver(void)
{
	static const WCHAR driver[] = L"Raven Test People\0Driver=people.dll\0Setup=people.dll\0";
	WCHAR path[MAX_PATH];
	DWORD usage = 0;
	WORD length = 0;
	while (SQLRemoveDriverW(L"Raven Test People", TRUE, &usage) && usage)
		;
	CHECK(SQLInstallDriverExW(driver, folder, path, MAX_PATH, &length, ODBC_INSTALL_COMPLETE, &usage) && usage == 1);
	return 0;
}

static int check_conversions(void)
{
	IDataConvert *convert;
	const LONG number = -42;
	const DBDATE day = {2024, 2, 29};
	DBLENGTH length = 0;
	DBSTATUS status = 99;
	WCHAR text[32];
	LONG back = 0;
	DOUBLE real = 0;
	CHECK(CoCreateInstance(&CLSID_OLEDB_CONVERSIONLIBRARY, NULL, CLSCTX_INPROC_SERVER, &IID_IDataConvert, (void **)&convert) == S_OK);
	CHECK(IDataConvert_CanConvert(convert, DBTYPE_WSTR, DBTYPE_I4) == S_OK && IDataConvert_CanConvert(convert, DBTYPE_DBTIME, DBTYPE_GUID) == S_FALSE);
	CHECK(IDataConvert_DataConvert(convert, DBTYPE_I4, DBTYPE_WSTR, sizeof number, &length, (void *)&number, text, sizeof text, DBSTATUS_S_OK, &status, 0, 0,
		DBDATACONVERT_DEFAULT) == S_OK);
	CHECK(status == DBSTATUS_S_OK && length == 6 && !lstrcmpW(text, L"-42"));
	CHECK(IDataConvert_DataConvert(convert, DBTYPE_WSTR, DBTYPE_I4, 6, &length, text, &back, sizeof back, DBSTATUS_S_OK, &status, 0, 0,
		DBDATACONVERT_DEFAULT) == S_OK && back == -42 && length == 4);
	CHECK(IDataConvert_DataConvert(convert, DBTYPE_STR, DBTYPE_R8, 4, &length, (void *)"2.50", &real, sizeof real, DBSTATUS_S_OK, &status, 0, 0,
		DBDATACONVERT_DEFAULT) == S_OK && real == 2.5);
	CHECK(IDataConvert_DataConvert(convert, DBTYPE_DBDATE, DBTYPE_WSTR, sizeof day, &length, (void *)&day, text, sizeof text, DBSTATUS_S_OK, &status, 0, 0,
		DBDATACONVERT_DEFAULT) == S_OK && !lstrcmpW(text, L"2024-02-29"));
	/* What does not fit is cut, and what is no number is refused. */
	CHECK(IDataConvert_DataConvert(convert, DBTYPE_WSTR, DBTYPE_WSTR, 20, &length, (void *)L"0123456789", text, 8, DBSTATUS_S_OK, &status, 0, 0,
		DBDATACONVERT_DEFAULT) == S_OK && status == DBSTATUS_S_TRUNCATED && length == 20 && !lstrcmpW(text, L"012"));
	CHECK(FAILED(IDataConvert_DataConvert(convert, DBTYPE_WSTR, DBTYPE_I4, 6, &length, (void *)L"abc", &back, sizeof back, DBSTATUS_S_OK, &status, 0, 0,
		DBDATACONVERT_DEFAULT)) && status != DBSTATUS_S_OK);
	IDataConvert_Release(convert);
	return 0;
}

static int check_provider(void)
{
	typedef struct {
		DBSTATUS states[3];
		LONG id;
		WCHAR name[8];
		WCHAR *note;
	} person;
	static const DBBINDING bindings[] = {
		{.iOrdinal = 1, .obValue = FIELD_OFFSET(person, id), .obStatus = FIELD_OFFSET(person, states), .dwPart = DBPART_VALUE | DBPART_STATUS,
			.cbMaxLen = 4, .wType = DBTYPE_I4},
		{.iOrdinal = 2, .obValue = FIELD_OFFSET(person, name), .obStatus = FIELD_OFFSET(person, states) + 4, .dwPart = DBPART_VALUE | DBPART_STATUS,
			.cbMaxLen = 16, .wType = DBTYPE_WSTR},
		{.iOrdinal = 5, .obValue = FIELD_OFFSET(person, note), .obStatus = FIELD_OFFSET(person, states) + 8, .dwPart = DBPART_VALUE | DBPART_STATUS,
			.cbMaxLen = 0, .wType = DBTYPE_WSTR | DBTYPE_BYREF},
	};
	static const WCHAR *const names[] = {L"Ann", L"Bob", L"Zo\xeb"};
	IDataInitialize *maker;
	IDBInitialize *source = NULL;
	IDBCreateSession *sessions;
	IDBCreateCommand *commands;
	ICommandText *command;
	IRowset *rows;
	IAccessor *accessors;
	IColumnsInfo *columns;
	IErrorInfo *problem = NULL;
	DBCOLUMNINFO *infos;
	OLECHAR *texts, *whole = NULL;
	HACCESSOR handle;
	DBORDINAL count = 0;
	DBCOUNTITEM got = 0;
	DBROWCOUNT affected;
	HROW list[4], *found = list;
	BSTR said = NULL;
	int index;
	CHECK(CoCreateInstance(&CLSID_MSDAINITIALIZE, NULL, CLSCTX_INPROC_SERVER, &IID_IDataInitialize, (void **)&maker) == S_OK);
	CHECK(IDataInitialize_GetDataSource(maker, NULL, CLSCTX_INPROC_SERVER, L"Provider=MSDASQL;Extended Properties=\"Driver={Raven Test People};UID=me\"",
		&IID_IDBInitialize, (IUnknown **)&source) == S_OK && source);
	CHECK(IDataInitialize_GetInitializationString(maker, (IUnknown *)source, FALSE, &whole) == S_OK && whole);
	CoTaskMemFree(whole);
	CHECK(IDBInitialize_Initialize(source) == S_OK && IDBInitialize_Initialize(source) == DB_E_ALREADYINITIALIZED);
	CHECK(IDBInitialize_QueryInterface(source, &IID_IDBCreateSession, (void **)&sessions) == S_OK);
	CHECK(IDBCreateSession_CreateSession(sessions, NULL, &IID_IDBCreateCommand, (IUnknown **)&commands) == S_OK);
	CHECK(IDBCreateCommand_CreateCommand(commands, NULL, &IID_ICommandText, (IUnknown **)&command) == S_OK);
	CHECK(ICommandText_Execute(command, NULL, &IID_IRowset, NULL, &affected, (IUnknown **)&rows) == DB_E_NOCOMMAND);
	/* What the driver says of a failure is there to be asked for. */
	SetErrorInfo(0, NULL);
	CHECK(ICommandText_SetCommandText(command, &DBGUID_DEFAULT, L"bad") == S_OK);
	CHECK(FAILED(ICommandText_Execute(command, NULL, &IID_IRowset, NULL, &affected, (IUnknown **)&rows)));
	CHECK(GetErrorInfo(0, &problem) == S_OK && problem && IErrorInfo_GetDescription(problem, &said) == S_OK);
	CHECK(!lstrcmpW(said, L"[People] that is no statement"));
	SysFreeString(said);
	IErrorInfo_Release(problem);
	CHECK(ICommandText_SetCommandText(command, &DBGUID_DEFAULT, L"SELECT * FROM people") == S_OK);
	CHECK(ICommandText_Execute(command, NULL, &IID_IRowset, NULL, &affected, (IUnknown **)&rows) == S_OK && rows);
	CHECK(IRowset_QueryInterface(rows, &IID_IColumnsInfo, (void **)&columns) == S_OK && IColumnsInfo_GetColumnInfo(columns, &count, &infos, &texts) == S_OK);
	CHECK(count == 5 && infos[0].iOrdinal == 1 && infos[0].wType == DBTYPE_I4 && infos[1].wType == DBTYPE_WSTR && infos[1].ulColumnSize == 30);
	CHECK(!lstrcmpW(infos[4].pwszName, L"note") && infos[4].dwFlags & DBCOLUMNFLAGS_ISLONG && infos[2].wType == DBTYPE_NUMERIC && infos[2].bScale == 2);
	CoTaskMemFree(infos);
	CoTaskMemFree(texts);
	IColumnsInfo_Release(columns);
	CHECK(IRowset_QueryInterface(rows, &IID_IAccessor, (void **)&accessors) == S_OK);
	CHECK(IAccessor_CreateAccessor(accessors, DBACCESSOR_ROWDATA, 3, bindings, 0, &handle, NULL) == S_OK);
	CHECK(IRowset_GetNextRows(rows, DB_NULL_HCHAPTER, 0, 4, &got, &found) == DB_S_ENDOFROWSET && got == 3);
	for (index = 0; index < 3; ++index) {
		person one = {{0}};
		CHECK(SUCCEEDED(IRowset_GetData(rows, list[index], handle, &one)) && one.id == index + 1 && !lstrcmpW(one.name, names[index]));
		CHECK(one.states[2] == (index ? DBSTATUS_S_ISNULL : DBSTATUS_S_OK) && (index || lstrlenW(one.note) == 300));
		CoTaskMemFree(one.note);
	}
	CHECK(IRowset_ReleaseRows(rows, got, list, NULL, NULL, NULL) == S_OK);
	CHECK(IRowset_RestartPosition(rows, DB_NULL_HCHAPTER) >= 0 && IRowset_GetNextRows(rows, DB_NULL_HCHAPTER, 1, 1, &got, &found) == S_OK && got == 1);
	{
		person one = {{0}};
		CHECK(SUCCEEDED(IRowset_GetData(rows, list[0], handle, &one)) && one.id == 2);
	}
	IRowset_ReleaseRows(rows, 1, list, NULL, NULL, NULL);
	IAccessor_ReleaseAccessor(accessors, handle, NULL);
	IAccessor_Release(accessors);
	/* The source and all in between live as long as the rows that need them. */
	ICommandText_Release(command);
	IDBCreateCommand_Release(commands);
	IDBCreateSession_Release(sessions);
	IDBInitialize_Release(source);
	CHECK(!IRowset_Release(rows));
	IDataInitialize_Release(maker);
	return 0;
}

/* Runs the script and gives its exit code. */
static DWORD run_script(void)
{
	WCHAR line[2 * MAX_PATH + 40];
	STARTUPINFOW start = {.cb = sizeof start};
	PROCESS_INFORMATION process;
	DWORD code = 0;
	wsprintfW(line, L"cscript.exe //nologo \"%s\\ado_tests.vbs\"", folder);
	if (!CreateProcessW(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &start, &process))
		return GetLastError();
	WaitForSingleObject(process.hProcess, INFINITE);
	GetExitCodeProcess(process.hProcess, &code);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return code;
}

int raven_entry(void)
{
	char text[64];
	DWORD written, script = 0;
	int line;
	GetModuleFileNameW(NULL, folder, MAX_PATH);
	folder[lstrlenW(folder) - lstrlenW(L"\\ado-client.exe")] = 0;
	CoInitialize(NULL);
	if (!(line = install_driver()) && !(line = check_conversions()) && !(line = check_provider()))
		script = run_script();
	if (line || script != 7) {
		wsprintfA(text, "FAIL line %d, script %u\r\n", line, script);
		WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &written, NULL);
	}
	CoUninitialize();
	ExitProcess(line || script != 7);
}
