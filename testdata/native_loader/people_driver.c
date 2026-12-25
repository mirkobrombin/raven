/* A driver of ODBC 3 for the test of the libraries of data access. It keeps one table of people in memory and understands the statements the test
 * and ADO send: SELECT, INSERT, UPDATE and DELETE with names in quotes and values as parameters, a procedure that doubles its first argument into
 * its second, and transactions as a copy of the table to go back to. */
/* The headers give its last argument another type on each width. */
#define SQLColAttributeW header_SQLColAttributeW
#include <windows.h>
#include <sql.h>
#include <sqlext.h>
#include <sqlucode.h>
#undef SQLColAttributeW

enum { COLUMNS = 5, PEOPLE = 16, PARAMETERS = 16, NOTE = 300 };
enum { NO_ROWS, TABLE, IDENTITY, TABLES_LIST, COLUMNS_LIST, KEYS_LIST };

typedef struct {
	BOOL used, there[COLUMNS];
	WCHAR text[COLUMNS][32];
} person;

typedef struct {
	SQLSMALLINT c_type;
	void *data;
	SQLLEN *length;
} parameter;

typedef struct {
	int kind;
	WCHAR state[6], text[80], statement[400];
	/* What the statement gives: its rows, by their places in the table. */
	int gives, rows[PEOPLE], count, at, offset, affected;
	const WCHAR *rest;
	parameter parameters[PARAMETERS];
} thing;

static const WCHAR *const names[COLUMNS] = {L"id", L"name", L"worth", L"born", L"note"};
static const SQLSMALLINT types[COLUMNS] = {SQL_INTEGER, SQL_WVARCHAR, SQL_DECIMAL, SQL_TYPE_TIMESTAMP, SQL_WLONGVARCHAR};
static const SQLULEN sizes[COLUMNS] = {10, 30, 10, 19, 1000};
static const person first[] = {
	{TRUE, {TRUE, TRUE, TRUE, TRUE, TRUE}, {L"1", L"Ann", L"10.5", L"1990-01-02 03:04:05"}},
	{TRUE, {TRUE, TRUE, FALSE, FALSE, FALSE}, {L"2", L"Bob"}},
	{TRUE, {TRUE, TRUE, TRUE, TRUE, FALSE}, {L"3", L"Zo\xeb", L"1234", L"2001-12-31 23:59:59"}},
};
static person people[PEOPLE], kept[PEOPLE];
static BOOL kept_any;
static int last;

static BOOL starts(const WCHAR *text, const WCHAR *with)
{
	const int length = lstrlenW(with);
	return CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, text, min(length, lstrlenW(text)), with, length) == CSTR_EQUAL;
}

static SQLRETURN complain(thing *self, const WCHAR *state, const WCHAR *text)
{
	lstrcpynW(self->state, state, 6);
	lstrcpynW(self->text, text, 80);
	return SQL_ERROR;
}

static SQLRETURN say(const WCHAR *text, void *out, int room, SQLSMALLINT *length)
{
	if (out && room > 0)
		lstrcpynW(out, text, room);
	if (length)
		*length = (SQLSMALLINT)lstrlenW(text);
	return !out || lstrlenW(text) < room ? SQL_SUCCESS : SQL_SUCCESS_WITH_INFO;
}

SQLRETURN SQL_API SQLAllocHandle(SQLSMALLINT kind, SQLHANDLE from, SQLHANDLE *out)
{
	thing *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	self->kind = kind;
	*out = self;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLFreeHandle(SQLSMALLINT kind, SQLHANDLE given)
{
	HeapFree(GetProcessHeap(), 0, given);
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLSetEnvAttr(SQLHENV env, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length) { return SQL_SUCCESS; }

static void bring_back(void)
{
	if (kept_any)
		CopyMemory(people, kept, sizeof people);
}

SQLRETURN SQL_API SQLSetConnectAttrW(SQLHDBC dbc, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	if (attribute == SQL_ATTR_AUTOCOMMIT) {
		kept_any = !value;
		CopyMemory(kept, people, sizeof people);
	}
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLGetConnectAttrW(SQLHDBC dbc, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	SQLSMALLINT size = 0;
	if (attribute != SQL_ATTR_CURRENT_CATALOG) {
		*(SQLUINTEGER *)out = attribute == SQL_ATTR_AUTOCOMMIT ? !kept_any : 0;
		return SQL_SUCCESS;
	}
	say(L"village", out, room / 2, &size);
	if (length)
		*length = size * 2;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLEndTran(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT how)
{
	if (how == SQL_ROLLBACK)
		bring_back();
	CopyMemory(kept, people, sizeof people);
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLGetDiagRecW(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT number, SQLWCHAR *state, SQLINTEGER *native, SQLWCHAR *text, SQLSMALLINT room,
	SQLSMALLINT *length)
{
	const thing *const self = given;
	if (number != 1 || !self->state[0])
		return SQL_NO_DATA;
	lstrcpyW(state, self->state);
	if (native)
		*native = 77;
	return say(self->text, text, room, length);
}
SQLRETURN SQL_API SQLGetDiagFieldW(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT number, SQLSMALLINT field, SQLPOINTER out, SQLSMALLINT room,
	SQLSMALLINT *length)
{
	return SQL_NO_DATA;
}

SQLRETURN SQL_API SQLDriverConnectW(SQLHDBC dbc, SQLHWND window, WCHAR *text, SQLSMALLINT text_length, WCHAR *out, SQLSMALLINT room, SQLSMALLINT *length,
	SQLUSMALLINT completion)
{
	WCHAR whole[400];
	lstrcpynW(whole, text, text_length == SQL_NTS ? 400 : min(text_length + 1, 400));
	if (!last) {
		CopyMemory(people, first, sizeof first);
		last = 3;
	}
	CharLowerW(whole);
	for (text = whole; *text; ++text)
		if (starts(text, L"pwd=wrong"))
			return complain(dbc, L"28000", L"[People] who are you");
	return say(whole, out, room, length);
}
SQLRETURN SQL_API SQLDisconnect(SQLHDBC dbc) { return SQL_SUCCESS; }

SQLRETURN SQL_API SQLGetInfoW(SQLHDBC dbc, SQLUSMALLINT what, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length)
{
	const WCHAR *text = NULL;
	int number = 0;
	SQLRETURN result;
	switch (what) {
	case SQL_IDENTIFIER_QUOTE_CHAR: text = L"\""; break;
	case SQL_DBMS_NAME: text = L"People"; break;
	case SQL_DBMS_VER: case SQL_DRIVER_VER: text = L"01.02.0003"; break;
	case SQL_DRIVER_ODBC_VER: text = L"03.51"; break;
	case SQL_DRIVER_NAME: text = L"PEOPLE.DLL"; break;
	case SQL_CATALOG_NAME_SEPARATOR: text = L"."; break;
	case SQL_DATA_SOURCE_READ_ONLY: text = L"N"; break;
	case SQL_TXN_CAPABLE: number = SQL_TC_ALL; break;
	case SQL_TXN_ISOLATION_OPTION: number = SQL_TXN_READ_COMMITTED; break;
	case SQL_MAX_TABLE_NAME_LEN: case SQL_MAX_COLUMN_NAME_LEN: number = 30; break;
	}
	if (!text && room <= 4) {
		*(SQLUSMALLINT *)out = (SQLUSMALLINT)number;
		if (room == 4 || what == SQL_TXN_ISOLATION_OPTION)
			*(SQLUINTEGER *)out = number;
		if (length)
			*length = room == 4 ? 4 : 2;
		return SQL_SUCCESS;
	}
	result = say(text ? text : L"", out, room / 2, length);
	if (length)
		*length *= 2;
	return result;
}
