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
