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
