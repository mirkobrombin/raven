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
