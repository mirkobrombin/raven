/* The manager of ODBC and the library of its installers: it installs two drivers of its own, one of each age, describes data sources for them and
 * uses each in both widths. The exit code is the line of the first check that failed. */
#include <windows.h>
#include <sql.h>
#include <sqlext.h>
#include <sqlucode.h>
#include <odbcinst.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static WCHAR folder[MAX_PATH];

static int check_installer(void)
{
	static const WCHAR modern[] = L"Raven Test Modern\0Driver=odbc-modern.dll\0Setup=odbc-modern.dll\0FileUsage=0\0";
	static const char old[] = "Raven Test Old\0Driver=odbc-old.dll\0Setup=odbc-old.dll\0";
	WCHAR text[1024], path[MAX_PATH], *at;
	char narrow[MAX_PATH], bytes[1024];
	DWORD usage = 0, code = 0;
	WORD length = 0;
	BOOL found = FALSE;
	UWORD mode;
	/* What an earlier run left. */
	while (SQLRemoveDriverW(L"Raven Test Modern", TRUE, &usage) && usage)
		;
	while (SQLRemoveDriverW(L"Raven Test Old", TRUE, &usage) && usage)
		;
	CHECK(!SQLRemoveDriverW(L"Raven Test Old", TRUE, &usage) && SQLInstallerErrorW(1, &code, text, 1024, &length) == SQL_SUCCESS);
	CHECK(code == ODBC_ERROR_COMPONENT_NOT_FOUND && length == lstrlenW(text) && SQLInstallerErrorW(2, &code, text, 1024, NULL) == SQL_NO_DATA);
	CHECK(SQLInstallDriverExW(modern, folder, path, MAX_PATH, &length, ODBC_INSTALL_INQUIRY, &usage) && !usage && !lstrcmpW(path, folder));
	CHECK(SQLInstallDriverExW(modern, folder, path, MAX_PATH, &length, ODBC_INSTALL_COMPLETE, &usage) && usage == 1);
	CHECK(SQLInstallDriverExW(modern, folder, path, MAX_PATH, &length, ODBC_INSTALL_COMPLETE, &usage) && usage == 2);
	CHECK(SQLRemoveDriverW(L"Raven Test Modern", FALSE, &usage) && usage == 1);
	WideCharToMultiByte(CP_ACP, 0, folder, -1, narrow, MAX_PATH, NULL, NULL);
	CHECK(SQLInstallDriverEx(old, narrow, bytes, MAX_PATH, &length, ODBC_INSTALL_COMPLETE, &usage) && usage == 1 && !lstrcmpA(bytes, narrow));
	CHECK(SQLGetInstalledDriversW(text, 1024, &length) && length);
	for (at = text; *at; at += lstrlenW(at) + 1)
		found |= !lstrcmpW(at, L"Raven Test Modern");
	CHECK(found);
	CHECK(SQLGetPrivateProfileStringW(L"Raven Test Modern", L"Driver", L"", text, 1024, L"ODBCINST.INI") == lstrlenW(folder) + 16);
	/* Names of sources. */
	CHECK(SQLValidDSNW(L"Raven People") && !SQLValidDSNW(L"a[b]") && !SQLValidDSN(""));
	CHECK(SQLSetConfigMode(ODBC_USER_DSN) && SQLGetConfigMode(&mode) && mode == ODBC_USER_DSN);
	CHECK(SQLConfigDataSourceW(NULL, ODBC_ADD_DSN, L"Raven Test Modern", L"DSN=Raven People\0Here\0"));
	CHECK(SQLGetConfigMode(&mode) && mode == ODBC_USER_DSN);
	CHECK(SQLConfigDataSource(NULL, ODBC_ADD_DSN, "Raven Test Old", "DSN=Raven Elders\0There\0"));
	CHECK(SQLGetPrivateProfileString("Raven Elders", "Place", "", bytes, 1024, "odbc.ini") == 5 && !lstrcmpA(bytes, "There"));
	CHECK(SQLGetPrivateProfileStringW(L"Raven People", L"Place", L"", text, 1024, L"ODBC.INI") == 4 && !lstrcmpW(text, L"Here"));
	CHECK(SQLGetPrivateProfileStringW(L"Raven People", L"Nothing", L"else", text, 3, L"ODBC.INI") == 2 && !lstrcmpW(text, L"el"));
	CHECK(!SQLConfigDataSourceW(NULL, ODBC_ADD_DSN, L"Raven Test Nobody", L"DSN=x\0"));
	CHECK(SQLInstallerErrorW(1, &code, NULL, 0, NULL) == SQL_SUCCESS_WITH_INFO && code == ODBC_ERROR_COMPONENT_NOT_FOUND);
	return 0;
}

static int check_lists(void)
{
	SQLHENV env;
	WCHAR name[64], about[128];
	char bytes[64], more[512];
	SQLSMALLINT length, about_length;
	SQLUSMALLINT way = SQL_FETCH_FIRST;
	int found = 0;
	CHECK(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env) == SQL_SUCCESS);
	CHECK(SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0) == SQL_SUCCESS);
	for (; SQLDataSourcesW(env, way, name, 64, &length, about, 128, &about_length) == SQL_SUCCESS; way = SQL_FETCH_NEXT) {
		CHECK(length == lstrlenW(name) && about_length == lstrlenW(about));
		found |= !lstrcmpW(name, L"Raven People") && !lstrcmpW(about, L"Raven Test Modern") ? 1 : 0;
		found |= !lstrcmpW(name, L"Raven Elders") && !lstrcmpW(about, L"Raven Test Old") ? 2 : 0;
	}
	CHECK(found == 3);
	CHECK(SQLDataSourcesW(env, 9, name, 64, NULL, NULL, 0, NULL) == SQL_ERROR);
	for (way = SQL_FETCH_FIRST; SQLDrivers(env, way, (SQLCHAR *)bytes, 64, &length, (SQLCHAR *)more, 512, &about_length) == SQL_SUCCESS; way = SQL_FETCH_NEXT) {
		const char *at;
		if (lstrcmpA(bytes, "Raven Test Modern"))
			continue;
		for (at = more; *at; at += lstrlenA(at) + 1)
			found |= !lstrcmpA(at, "FileUsage=0") ? 4 : 0;
		CHECK(at == more + about_length);
	}
	CHECK(found == 7);
	CHECK(SQLFreeHandle(SQL_HANDLE_ENV, env) == SQL_SUCCESS && SQLFreeHandle(SQL_HANDLE_ENV, NULL) == SQL_INVALID_HANDLE);
	return 0;
}

/* The state of the last thing that went wrong. */
static BOOL failed_with(SQLSMALLINT kind, SQLHANDLE of, const WCHAR *state)
{
	WCHAR said[6], text[128];
	SQLINTEGER native;
	return SQL_SUCCEEDED(SQLGetDiagRecW(kind, of, 1, said, &native, text, 128, NULL)) && !lstrcmpW(said, state);
}

static int check_order(SQLHENV env)
{
	SQLHDBC dbc;
	SQLHSTMT stmt;
	SQLRETURN last;
	SQLINTEGER count;
	SQLUINTEGER number = 0;
	char text[8], origin[20];
	SQLSMALLINT length;
	CHECK(SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc) == SQL_ERROR && failed_with(SQL_HANDLE_ENV, env, L"HY010"));
	CHECK(SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)9, 0) == SQL_ERROR && failed_with(SQL_HANDLE_ENV, env, L"HY024"));
	CHECK(SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0) == SQL_SUCCESS);
	CHECK(SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc) == SQL_SUCCESS && SQLFreeHandle(SQL_HANDLE_ENV, env) == SQL_ERROR);
	CHECK(SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt) == SQL_ERROR && !stmt && failed_with(SQL_HANDLE_DBC, dbc, L"08003"));
	CHECK(SQLConnectW(dbc, (SQLWCHAR *)L"Raven Nobody", SQL_NTS, NULL, 0, NULL, 0) == SQL_ERROR && failed_with(SQL_HANDLE_DBC, dbc, L"IM002"));
	CHECK(SQLGetDiagField(SQL_HANDLE_DBC, dbc, 0, SQL_DIAG_NUMBER, &count, 0, NULL) == SQL_SUCCESS && count == 1);
	CHECK(SQLGetDiagField(SQL_HANDLE_DBC, dbc, 0, SQL_DIAG_RETURNCODE, &last, 0, NULL) == SQL_SUCCESS && last == SQL_ERROR);
	CHECK(SQLGetDiagField(SQL_HANDLE_DBC, dbc, 1, SQL_DIAG_CLASS_ORIGIN, origin, 20, &length) == SQL_SUCCESS && !lstrcmpA(origin, "ODBC 3.0") && length == 8);
	CHECK(SQLGetDiagRec(SQL_HANDLE_DBC, dbc, 1, (SQLCHAR *)text, NULL, (SQLCHAR *)text, 0, &length) == SQL_SUCCESS_WITH_INFO && length > 40);
	CHECK(SQLGetDiagRec(SQL_HANDLE_DBC, dbc, 2, NULL, NULL, NULL, 0, NULL) == SQL_NO_DATA);
	CHECK(SQLDriverConnectW(dbc, NULL, (SQLWCHAR *)L"UID=x", SQL_NTS, NULL, 0, NULL, SQL_DRIVER_NOPROMPT) == SQL_ERROR && failed_with(SQL_HANDLE_DBC, dbc, L"IM002"));
	CHECK(SQLDisconnect(dbc) == SQL_ERROR && failed_with(SQL_HANDLE_DBC, dbc, L"08003"));
	CHECK(SQLGetConnectAttr(dbc, SQL_ATTR_AUTOCOMMIT, &number, 0, NULL) == SQL_SUCCESS && number == SQL_AUTOCOMMIT_ON);
	CHECK(SQLFreeHandle(SQL_HANDLE_DBC, dbc) == SQL_SUCCESS);
	return 0;
}

/* The driver in UTF-16, asked in both widths. */
static int check_modern(SQLHENV env)
{
	SQLHDBC dbc;
	SQLHSTMT stmt;
	SQLHANDLE one, two;
	HMODULE library;
	const WCHAR *seen;
	const int *alive;
	WCHAR text[128];
	char bytes[128];
	SQLSMALLINT length, count, type;
	SQLUSMALLINT number, all[100];
	SQLUINTEGER timeout;
	SQLINTEGER native, id, size;
	SQLULEN width;
	SQLLEN many;
	SQLPOINTER token;
	CHECK(SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc) == SQL_SUCCESS);
	/* Set before there is a driver, and given to it then. */
	CHECK(SQLSetConnectAttr(dbc, SQL_ATTR_LOGIN_TIMEOUT, (SQLPOINTER)12, 0) == SQL_SUCCESS);
	CHECK(SQLConnect(dbc, (SQLCHAR *)"Raven People and more", 12, (SQLCHAR *)"ann", SQL_NTS, (SQLCHAR *)"wrong", SQL_NTS) == SQL_ERROR);
	CHECK(SQLGetDiagRec(SQL_HANDLE_DBC, dbc, 1, (SQLCHAR *)bytes, &native, (SQLCHAR *)bytes + 8, 100, &length) == SQL_SUCCESS);
	CHECK(!lstrcmpA(bytes, "28000") && native == 77 && !lstrcmpA(bytes + 8, "[Test] who are you") && length == 18);
	CHECK(SQLConnect(dbc, (SQLCHAR *)"Raven People", SQL_NTS, (SQLCHAR *)"ann\xe9", SQL_NTS, NULL, 0) == SQL_SUCCESS);
	CHECK((library = GetModuleHandleW(L"odbc-modern.dll")) && (seen = (void *)GetProcAddress(library, "seen")) && (alive = (void *)GetProcAddress(library, "alive")));
	CHECK(!lstrcmpW(seen, L"Raven People/ann\u00e9/-"));
	CHECK(SQLGetConnectAttrW(dbc, SQL_ATTR_LOGIN_TIMEOUT, &timeout, 0, NULL) == SQL_SUCCESS && timeout == 12);
	CHECK(SQLSetConnectAttr(dbc, SQL_ATTR_CURRENT_CATALOG, "d\xe9pot", SQL_NTS) == SQL_SUCCESS);
	CHECK(SQLGetConnectAttrW(dbc, SQL_ATTR_CURRENT_CATALOG, text, sizeof text, &size) == SQL_SUCCESS && !lstrcmpW(text, L"d\u00e9pot") && size == 10);
	CHECK(SQLGetConnectAttr(dbc, SQL_ATTR_CURRENT_CATALOG, bytes, 4, &size) == SQL_SUCCESS_WITH_INFO && !lstrcmpA(bytes, "d\xe9p") && size == 5);
	CHECK(SQLGetInfo(dbc, SQL_DBMS_NAME, bytes, 128, &length) == SQL_SUCCESS && !lstrcmpA(bytes, "Caf\xe9 people") && length == 11);
	CHECK(SQLGetInfoW(dbc, SQL_DBMS_NAME, text, sizeof text, &length) == SQL_SUCCESS && length == 22);
	CHECK(SQLGetInfo(dbc, SQL_MAX_CONCURRENT_ACTIVITIES, &number, 0, NULL) == SQL_SUCCESS && number == 9);
	CHECK(SQLGetInfo(dbc, SQL_DM_VER, bytes, 128, NULL) == SQL_SUCCESS && !memcmp(bytes, "03.", 3));
	CHECK(SQLGetFunctions(dbc, SQL_API_SQLFETCH, &number) == SQL_SUCCESS && number);
	CHECK(SQLGetFunctions(dbc, SQL_API_SQLSETPOS, &number) == SQL_SUCCESS && !number);
	CHECK(SQLGetFunctions(dbc, SQL_API_ALL_FUNCTIONS, all) == SQL_SUCCESS && all[SQL_API_SQLTABLES] && !all[SQL_API_SQLFOREIGNKEYS]);
	/* Statements. */
	CHECK(SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt) == SQL_SUCCESS && *alive == 3);
	CHECK(SQLFetch(stmt) == SQL_ERROR && failed_with(SQL_HANDLE_STMT, stmt, L"HY010"));
	CHECK(SQLExecute(stmt) == SQL_ERROR && SQLCloseCursor(stmt) == SQL_ERROR && failed_with(SQL_HANDLE_STMT, stmt, L"24000"));
	CHECK(SQLExecDirect(stmt, (SQLCHAR *)"bad", SQL_NTS) == SQL_ERROR && failed_with(SQL_HANDLE_STMT, stmt, L"42000"));
	CHECK(SQLGetDiagRec(SQL_HANDLE_STMT, stmt, 1, NULL, NULL, (SQLCHAR *)bytes, 12, &length) == SQL_SUCCESS_WITH_INFO && !lstrcmpA(bytes, "[Test] caf\xe9"));
	CHECK(SQLExecDirect(stmt, (SQLCHAR *)"select \xe9 junk", 8) == SQL_SUCCESS && !lstrcmpW(seen, L"select \u00e9"));
	CHECK(SQLNumResultCols(stmt, &count) == SQL_SUCCESS && count == 2);
	CHECK(SQLDescribeCol(stmt, 2, (SQLCHAR *)bytes, 128, &length, &type, &width, NULL, NULL) == SQL_SUCCESS);
	CHECK(!lstrcmpA(bytes, "pr\xe9nom") && length == 6 && type == SQL_VARCHAR && width == 20);
	CHECK(SQLColAttributeW(stmt, 2, SQL_DESC_NAME, text, sizeof text, &length, NULL) == SQL_SUCCESS && !lstrcmpW(text, L"pr\u00e9nom") && length == 12);
	/* The number of ODBC 2 for the same field. */
	CHECK(SQLColAttributes(stmt, 0, SQL_COLUMN_COUNT, NULL, 0, NULL, &many) == SQL_SUCCESS && many == 2);
	for (count = 1; SQLFetch(stmt) == SQL_SUCCESS; ++count)
		CHECK(SQLGetData(stmt, 1, SQL_C_LONG, &id, 0, &many) == SQL_SUCCESS && id == count);
	CHECK(count == 4 && SQLCloseCursor(stmt) == SQL_SUCCESS);
	CHECK(SQLTables(stmt, NULL, 0, (SQLCHAR *)"dbo", SQL_NTS, (SQLCHAR *)"p%rest", 2, NULL, 0) == SQL_SUCCESS && !lstrcmpW(seen, L"-|dbo|p%|0"));
	CHECK(SQLFreeStmt(stmt, SQL_CLOSE) == SQL_SUCCESS);
	/* Data that the program gives while the statement runs. */
	CHECK(SQLPrepareW(stmt, (SQLWCHAR *)L"ask", SQL_NTS) == SQL_SUCCESS && SQLExecute(stmt) == SQL_NEED_DATA && SQLFetch(stmt) == SQL_ERROR);
	CHECK(SQLParamData(stmt, &token) == SQL_NEED_DATA && token == (SQLPOINTER)7);
	CHECK(SQLPutData(stmt, (SQLPOINTER)L"given", 10) == SQL_SUCCESS && SQLParamData(stmt, &token) == SQL_SUCCESS && !lstrcmpW(seen, L"given"));
	CHECK(SQLPutData(stmt, NULL, 0) == SQL_ERROR && failed_with(SQL_HANDLE_STMT, stmt, L"HY010"));
	/* Descriptors: the program's own handles, and the driver's for the driver. */
	CHECK(SQLGetStmtAttr(stmt, SQL_ATTR_APP_ROW_DESC, &one, 0, NULL) == SQL_SUCCESS && one && one != stmt);
	CHECK(SQLGetStmtAttr(stmt, SQL_ATTR_APP_ROW_DESC, &two, 0, NULL) == SQL_SUCCESS && one == two);
	CHECK(SQLAllocHandle(SQL_HANDLE_DESC, dbc, &two) == SQL_SUCCESS && SQLSetStmtAttr(stmt, SQL_ATTR_APP_PARAM_DESC, two, 0) == SQL_SUCCESS);
	CHECK(!lstrcmpW(seen, L"set 10011 4") && SQLFreeHandle(SQL_HANDLE_DESC, two) == SQL_SUCCESS && SQLFreeHandle(SQL_HANDLE_DESC, one) == SQL_ERROR);
	CHECK(SQLEndTran(SQL_HANDLE_ENV, env, SQL_ROLLBACK) == SQL_SUCCESS && !lstrcmpW(seen, L"end 2 1"));
	CHECK(SQLFreeHandle(SQL_HANDLE_DBC, dbc) == SQL_ERROR && *alive == 3);
	/* What is still open ends with the connection, and the driver goes. */
	CHECK(SQLDisconnect(dbc) == SQL_SUCCESS);
	CHECK(SQLFreeHandle(SQL_HANDLE_STMT, dbc) == SQL_INVALID_HANDLE);
	CHECK(!GetModuleHandleW(L"odbc-modern.dll"));
	CHECK(SQLFreeHandle(SQL_HANDLE_DBC, dbc) == SQL_SUCCESS);
	return 0;
}

/* The driver of ODBC 2 under a program of ODBC 3 in UTF-16. */
static int check_old(SQLHENV env)
{
	SQLHDBC dbc;
	SQLHSTMT stmt;
	HMODULE library;
	const char *seen;
	WCHAR text[128], state[6];
	SQLSMALLINT length, room;
	SQLUSMALLINT number, states[2] = {9, 9};
	SQLULEN fetched = 0;
	SQLINTEGER native;
	SQLLEN many;
	CHECK(SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc) == SQL_SUCCESS);
	CHECK(SQLDriverConnectW(dbc, NULL, (SQLWCHAR *)L"Driver={Raven Test Old};UID=ann;Odd={a;b}", SQL_NTS, text, 128, &length, SQL_DRIVER_NOPROMPT) == SQL_SUCCESS);
	CHECK(!lstrcmpW(text, L"Driver={Raven Test Old};UID=ann;Odd={a;b};SEEN=1") && length == lstrlenW(text));
	CHECK((library = GetModuleHandleW(L"odbc-old.dll")) && (seen = (void *)GetProcAddress(library, "seen")));
	CHECK(SQLSetConnectAttrW(dbc, SQL_ATTR_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_OFF, 0) == SQL_SUCCESS && !lstrcmpA(seen, "option 102 0"));
	CHECK(SQLGetInfoW(dbc, SQL_DBMS_NAME, text, sizeof text, &length) == SQL_SUCCESS && !lstrcmpW(text, L"Caf\u00e9 people") && length == 22);
	CHECK(SQLGetFunctions(dbc, SQL_API_SQLFETCHSCROLL, &number) == SQL_SUCCESS && number);
	CHECK(SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt) == SQL_SUCCESS);
	/* The state in the words of ODBC 3; the driver says it only once, the manager as often as it is asked. */
	CHECK(SQLExecDirectW(stmt, (SQLWCHAR *)L"bad", SQL_NTS) == SQL_ERROR && failed_with(SQL_HANDLE_STMT, stmt, L"HY000"));
	CHECK(SQLGetDiagRecW(SQL_HANDLE_STMT, stmt, 1, state, &native, text, 128, &room) == SQL_SUCCESS && native == 55 && !lstrcmpW(text, L"[Test] caf\u00e9 is no statement"));
	CHECK(SQLErrorW(NULL, NULL, stmt, state, &native, text, 128, &room) == SQL_SUCCESS && SQLErrorW(NULL, NULL, stmt, state, &native, text, 128, &room) == SQL_NO_DATA);
	CHECK(SQLExecDirectW(stmt, (SQLWCHAR *)L"\u00e9", SQL_NTS) == SQL_SUCCESS && !lstrcmpA(seen, "\xe9"));
	CHECK(SQLColAttributeW(stmt, 2, SQL_DESC_NAME, text, sizeof text, &length, NULL) == SQL_SUCCESS && !lstrcmpW(text, L"pr\u00e9nom") && length == 12);
	CHECK(SQLColAttribute(stmt, 0, SQL_DESC_COUNT, NULL, 0, NULL, (void *)&many) == SQL_SUCCESS && many == 2);
	/* Two rows at once, by attributes that the driver has never heard of. */
	CHECK(SQLSetStmtAttrW(stmt, SQL_ATTR_ROW_ARRAY_SIZE, (SQLPOINTER)2, 0) == SQL_SUCCESS && SQLSetStmtAttrW(stmt, SQL_ATTR_ROWS_FETCHED_PTR, &fetched, 0) == SQL_SUCCESS);
	CHECK(SQLSetStmtAttrW(stmt, SQL_ATTR_ROW_STATUS_PTR, states, 0) == SQL_SUCCESS);
	CHECK(SQLFetchScroll(stmt, SQL_FETCH_NEXT, 0) == SQL_SUCCESS && fetched == 2 && states[1] == SQL_ROW_SUCCESS);
	CHECK(SQLFetch(stmt) == SQL_SUCCESS && fetched == 1 && states[1] == SQL_ROW_NOROW && SQLFetch(stmt) == SQL_NO_DATA && !fetched);
	CHECK(SQLCloseCursor(stmt) == SQL_SUCCESS && SQLEndTran(SQL_HANDLE_DBC, dbc, SQL_COMMIT) == SQL_SUCCESS && !lstrcmpA(seen, "transact 0"));
	CHECK(SQLFreeHandle(SQL_HANDLE_STMT, stmt) == SQL_SUCCESS && SQLDisconnect(dbc) == SQL_SUCCESS && SQLFreeHandle(SQL_HANDLE_DBC, dbc) == SQL_SUCCESS);
	return 0;
}

/* A program of ODBC 2, which finds the functions by their numbers. */
static int check_numbers(void)
{
	typedef SQLRETURN (SQL_API *make_env)(SQLHENV *);
	typedef SQLRETURN (SQL_API *make_child)(SQLHANDLE, SQLHANDLE *);
	typedef SQLRETURN (SQL_API *connect)(SQLHDBC, const char *, SQLSMALLINT, const char *, SQLSMALLINT, const char *, SQLSMALLINT);
	typedef SQLRETURN (SQL_API *execute)(SQLHSTMT, const char *, SQLINTEGER);
	typedef SQLRETURN (SQL_API *error)(SQLHENV, SQLHDBC, SQLHSTMT, char *, SQLINTEGER *, char *, SQLSMALLINT, SQLSMALLINT *);
	typedef SQLRETURN (SQL_API *one)(SQLHANDLE);
	const HMODULE library = GetModuleHandleW(L"odbc32.dll");
#define NUMBERED(type, number) ((type)(void *)GetProcAddress(library, MAKEINTRESOURCEA(number)))
	SQLHENV env;
	SQLHDBC dbc;
	SQLHSTMT stmt;
	SQLINTEGER native;
	char state[6], text[80];
	CHECK(NUMBERED(make_env, 2)(&env) == SQL_SUCCESS && NUMBERED(make_child, 1)(env, &dbc) == SQL_SUCCESS);
	CHECK(NUMBERED(connect, 7)(dbc, "Raven Elders", SQL_NTS, "bob", SQL_NTS, "word", SQL_NTS) == SQL_SUCCESS);
	CHECK(NUMBERED(make_child, 3)(dbc, &stmt) == SQL_SUCCESS && NUMBERED(execute, 11)(stmt, "bad", SQL_NTS) == SQL_ERROR);
	/* States as ODBC 2 has them. */
	CHECK(NUMBERED(error, 10)(env, dbc, stmt, state, &native, text, sizeof text, NULL) == SQL_SUCCESS && !lstrcmpA(state, "S1000"));
	CHECK(GetProcAddress(library, MAKEINTRESOURCEA(107)) == GetProcAddress(library, "SQLConnectW") && NUMBERED(connect, 207) == NUMBERED(connect, 7));
	CHECK(NUMBERED(one, 9)(dbc) == SQL_SUCCESS && NUMBERED(one, 14)(dbc) == SQL_SUCCESS && NUMBERED(one, 15)(env) == SQL_SUCCESS);
	return 0;
}

static int check_end(void)
{
	DWORD usage = 9;
	WCHAR text[64];
	CHECK(SQLConfigDataSourceW(NULL, ODBC_REMOVE_DSN, L"Raven Test Modern", L"DSN=Raven People\0"));
	CHECK(!SQLGetPrivateProfileStringW(L"Raven People", L"Place", L"", text, 64, L"ODBC.INI"));
	/* The sources of a driver go with it. */
	CHECK(SQLRemoveDriver("Raven Test Old", TRUE, &usage) && !usage);
	CHECK(!SQLGetPrivateProfileStringW(L"ODBC Data Sources", L"Raven Elders", L"", text, 64, L"ODBC.INI"));
	CHECK(SQLRemoveDriverW(L"Raven Test Modern", TRUE, &usage) && !usage);
	return 0;
}

static int run(void)
{
	SQLHENV env;
	int line;
	GetModuleFileNameW(NULL, folder, MAX_PATH);
	folder[lstrlenW(folder) - lstrlenW(L"\\odbc-client.exe")] = 0;
	if ((line = check_installer()) || (line = check_lists()))
		return line;
	CHECK(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env) == SQL_SUCCESS);
	if ((line = check_order(env)) || (line = check_modern(env)) || (line = check_old(env)) || (line = check_numbers()) || (line = check_end()))
		return line;
	CHECK(SQLFreeHandle(SQL_HANDLE_ENV, env) == SQL_SUCCESS);
	return 0;
}

int raven_entry(void)
{
	const int result = run();
	ExitProcess(result);
}
