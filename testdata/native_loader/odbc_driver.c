/* A driver of ODBC for the test of the manager, with one table of three people in memory. Built with MODERN it is one of ODBC 3 in UTF-16, without
 * it one of ODBC 2 in the code page of the system, which lacks all that ODBC 3 brought. */
#ifdef MODERN
#define SQLColAttributeW header_SQLColAttributeW
#else
#define SQLConnect header_SQLConnect
#define SQLDriverConnect header_SQLDriverConnect
#define SQLExecDirect header_SQLExecDirect
#define SQLPrepare header_SQLPrepare
#define SQLDescribeCol header_SQLDescribeCol
#define SQLTables header_SQLTables
#endif
#include <windows.h>
#include <sql.h>
#include <sqlext.h>
#include <sqlucode.h>
#include <odbcinst.h>
/* The driver defines these with texts of its own kind of letters. */
#undef SQLColAttributeW
#undef SQLConnect
#undef SQLDriverConnect
#undef SQLExecDirect
#undef SQLPrepare
#undef SQLDescribeCol
#undef SQLTables

#ifdef MODERN
typedef WCHAR letter;
#define T(text) L##text
#define F(name) name##W
#define UNIT 2
#define copy_text lstrcpynW
#define join_text lstrcatW
#define length_of lstrlenW
#define compare lstrcmpW
#define format wsprintfW
#else
typedef char letter;
#define T(text) text
#define F(name) name
#define UNIT 1
#define copy_text lstrcpynA
#define join_text lstrcatA
#define length_of lstrlenA
#define compare lstrcmpA
#define format wsprintfA
#endif

typedef struct {
	int kind, version, row, needs, commits;
	letter state[6], text[80], source[40];
	SQLUSMALLINT rowset;
	SQLUINTEGER timeout, automatic;
	SQLLEN *length;
} thing;

/* What the manager passed on, for the program to look at. */
letter seen[256];
int alive;

static SQLRETURN complain(thing *self, const letter *state, const letter *text)
{
	copy_text(self->state, state, 6);
	copy_text(self->text, text, 80);
	return SQL_ERROR;
}

static SQLRETURN make(int kind, SQLHANDLE *out)
{
	thing *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	self->kind = kind;
	self->automatic = 1;
	*out = self;
	++alive;
	return SQL_SUCCESS;
}

static SQLRETURN drop(SQLHANDLE given)
{
	HeapFree(GetProcessHeap(), 0, given);
	--alive;
	return SQL_SUCCESS;
}

static SQLRETURN say(const letter *text, void *out, int room, SQLSMALLINT *length)
{
	if (out && room > 0)
		copy_text(out, text, room);
	if (length)
		*length = (SQLSMALLINT)length_of(text);
	return length_of(text) < room ? SQL_SUCCESS : SQL_SUCCESS_WITH_INFO;
}

#ifdef MODERN
SQLRETURN SQL_API SQLAllocHandle(SQLSMALLINT kind, SQLHANDLE from, SQLHANDLE *out)
{
	const SQLRETURN result = make(kind, out);
	/* The version of the environment reaches the connections. */
	if (from)
		((thing *)*out)->version = ((thing *)from)->version;
	return result;
}
SQLRETURN SQL_API SQLFreeHandle(SQLSMALLINT kind, SQLHANDLE given) { return ((thing *)given)->kind == kind ? drop(given) : SQL_INVALID_HANDLE; }
SQLRETURN SQL_API SQLSetEnvAttr(SQLHENV env, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	((thing *)env)->version = attribute == SQL_ATTR_ODBC_VERSION ? (int)(LONG_PTR)value : 0;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLSetConnectAttrW(SQLHDBC dbc, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	thing *const self = dbc;
	switch (attribute) {
	case SQL_ATTR_LOGIN_TIMEOUT: self->timeout = (SQLUINTEGER)(ULONG_PTR)value; return SQL_SUCCESS;
	case SQL_ATTR_AUTOCOMMIT: self->automatic = (SQLUINTEGER)(ULONG_PTR)value; return SQL_SUCCESS;
	case SQL_ATTR_CURRENT_CATALOG: copy_text(self->source, value, length == SQL_NTS ? 40 : length / 2 + 1); return SQL_SUCCESS;
	}
	return complain(self, T("HYC00"), T("[Test] no such attribute"));
}
SQLRETURN SQL_API SQLGetConnectAttrW(SQLHDBC dbc, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	thing *const self = dbc;
	SQLSMALLINT size;
	SQLRETURN result;
	if (attribute == SQL_ATTR_LOGIN_TIMEOUT || attribute == SQL_ATTR_AUTOCOMMIT) {
		*(SQLUINTEGER *)out = attribute == SQL_ATTR_AUTOCOMMIT ? self->automatic : self->timeout;
		return SQL_SUCCESS;
	}
	result = say(self->source, out, room / 2, &size);
	*length = size * 2;
	return result;
}
SQLRETURN SQL_API SQLEndTran(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT how)
{
	wsprintfW(seen, L"end %d %d", kind, how);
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
	const thing *const self = given;
	SQLRETURN result;
	if (field == SQL_DIAG_NUMBER) {
		*(SQLINTEGER *)out = self->state[0] != 0;
		return SQL_SUCCESS;
	}
	if (number != 1 || !self->state[0])
		return SQL_NO_DATA;
	result = say(field == SQL_DIAG_SQLSTATE ? self->state : L"people", out, room / 2, length);
	*length *= 2;
	return result;
}
SQLRETURN SQL_API SQLSetStmtAttrW(SQLHSTMT stmt, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	wsprintfW(seen, L"set %d %d", attribute, value ? ((thing *)value)->kind : 0);
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLGetStmtAttrW(SQLHSTMT stmt, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	/* The statement stands in for its own descriptors. */
	*(SQLHANDLE *)out = stmt;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLCloseCursor(SQLHSTMT stmt)
{
	((thing *)stmt)->row = 0;
	return SQL_SUCCESS;
}
#else
SQLRETURN SQL_API SQLAllocEnv(SQLHENV *out) { return make(SQL_HANDLE_ENV, out); }
SQLRETURN SQL_API SQLAllocConnect(SQLHENV env, SQLHDBC *out) { return make(SQL_HANDLE_DBC, out); }
SQLRETURN SQL_API SQLAllocStmt(SQLHDBC dbc, SQLHSTMT *out) { return make(SQL_HANDLE_STMT, out); }
SQLRETURN SQL_API SQLFreeEnv(SQLHENV env) { return drop(env); }
SQLRETURN SQL_API SQLFreeConnect(SQLHDBC dbc) { return drop(dbc); }
SQLRETURN SQL_API SQLSetConnectOption(SQLHDBC dbc, SQLUSMALLINT option, SQLULEN value)
{
	wsprintfA(seen, "option %u %u", option, (UINT)value);
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLSetStmtOption(SQLHSTMT stmt, SQLUSMALLINT option, SQLULEN value)
{
	((thing *)stmt)->rowset = option == SQL_ROWSET_SIZE ? (SQLUSMALLINT)value : 1;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLTransact(SQLHENV env, SQLHDBC dbc, SQLUSMALLINT how)
{
	wsprintfA(seen, "transact %u", how);
	return SQL_SUCCESS;
}
/* Says each thing once. */
SQLRETURN SQL_API SQLError(SQLHENV env, SQLHDBC dbc, SQLHSTMT stmt, SQLCHAR *state, SQLINTEGER *native, SQLCHAR *text, SQLSMALLINT room, SQLSMALLINT *length)
{
	thing *const self = stmt ? stmt : dbc ? dbc : env;
	if (!self->state[0])
		return SQL_NO_DATA;
	lstrcpyA((char *)state, self->state);
	*native = 55;
	self->state[0] = 0;
	return say(self->text, text, room, length);
}
#endif

SQLRETURN SQL_API F(SQLConnect)(SQLHDBC dbc, letter *source, SQLSMALLINT source_length, letter *user, SQLSMALLINT user_length, letter *word, SQLSMALLINT word_length)
{
	format(seen, T("%s/%s/%s"), source, user ? user : T("-"), word ? word : T("-"));
	copy_text(((thing *)dbc)->source, T("people"), 40);
	return word && !compare(word, T("wrong")) ? complain(dbc, T("28000"), T("[Test] who are you")) : SQL_SUCCESS;
}

SQLRETURN SQL_API F(SQLDriverConnect)(SQLHDBC dbc, SQLHWND window, letter *text, SQLSMALLINT text_length, letter *out, SQLSMALLINT room, SQLSMALLINT *length,
	SQLUSMALLINT completion)
{
	copy_text(seen, text, 200);
	join_text(seen, T(";SEEN=1"));
	return say(seen, out, room, length);
}

SQLRETURN SQL_API SQLDisconnect(SQLHDBC dbc) { return SQL_SUCCESS; }

SQLRETURN SQL_API F(SQLGetInfo)(SQLHDBC dbc, SQLUSMALLINT what, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length)
{
	SQLRETURN result;
	if (what == SQL_MAX_CONCURRENT_ACTIVITIES) {
		*(SQLUSMALLINT *)out = 9;
		return SQL_SUCCESS;
	}
	result = say(T("Caf\xe9 people"), out, room / UNIT, length);
	*length *= UNIT;
	return result;
}

static SQLRETURN run(thing *self, const letter *text)
{
	copy_text(seen, text, 256);
	self->row = 0;
	if (!compare(text, T("bad")))
		return complain(self, sizeof(letter) == 1 ? T("S1000") : T("42000"), T("[Test] caf\xe9 is no statement"));
	if (!compare(text, T("ask")))
		return self->needs = 1, SQL_NEED_DATA;
	return SQL_SUCCESS;
}

SQLRETURN SQL_API F(SQLExecDirect)(SQLHSTMT stmt, letter *text, SQLINTEGER length)
{
	letter whole[256];
	copy_text(whole, text, length == SQL_NTS ? 256 : length + 1);
	return run(stmt, whole);
}

SQLRETURN SQL_API F(SQLPrepare)(SQLHSTMT stmt, letter *text, SQLINTEGER length)
{
	copy_text(((thing *)stmt)->source, text, 40);
	return SQL_SUCCESS;
}

SQLRETURN SQL_API SQLExecute(SQLHSTMT stmt) { return run(stmt, ((thing *)stmt)->source); }

SQLRETURN SQL_API SQLParamData(SQLHSTMT stmt, SQLPOINTER *value)
{
	thing *const self = stmt;
	*value = (SQLPOINTER)7;
	return self->needs ? self->needs = 0, SQL_NEED_DATA : SQL_SUCCESS;
}

SQLRETURN SQL_API SQLPutData(SQLHSTMT stmt, SQLPOINTER data, SQLLEN length)
{
	copy_text(seen, data, 256);
	return SQL_SUCCESS;
}

SQLRETURN SQL_API SQLFreeStmt(SQLHSTMT stmt, SQLUSMALLINT option)
{
	if (option == SQL_DROP)
		return drop(stmt);
	((thing *)stmt)->row = 0;
	return SQL_SUCCESS;
}

SQLRETURN SQL_API SQLFetch(SQLHSTMT stmt)
{
	thing *const self = stmt;
	return self->row < 3 ? ++self->row, SQL_SUCCESS : SQL_NO_DATA;
}

SQLRETURN SQL_API SQLExtendedFetch(SQLHSTMT stmt, SQLUSMALLINT way, SQLLEN row, SQLULEN *count, SQLUSMALLINT *states)
{
	thing *const self = stmt;
	SQLUSMALLINT index;
	for (index = 0, *count = 0; index < max(self->rowset, 1); ++index) {
		states[index] = self->row < 3 ? SQL_ROW_SUCCESS : SQL_ROW_NOROW;
		if (self->row < 3)
			++self->row, ++*count;
	}
	return *count ? SQL_SUCCESS : SQL_NO_DATA;
}

SQLRETURN SQL_API SQLNumResultCols(SQLHSTMT stmt, SQLSMALLINT *count)
{
	*count = 2;
	return SQL_SUCCESS;
}

SQLRETURN SQL_API F(SQLDescribeCol)(SQLHSTMT stmt, SQLUSMALLINT column, letter *name, SQLSMALLINT room, SQLSMALLINT *length, SQLSMALLINT *type, SQLULEN *size,
	SQLSMALLINT *digits, SQLSMALLINT *nullable)
{
	*type = column == 1 ? SQL_INTEGER : SQL_VARCHAR;
	*size = column == 1 ? 10 : 20;
	return say(column == 1 ? T("id") : T("pr\xe9nom"), name, room, length);
}

#ifdef MODERN
SQLRETURN SQL_API SQLColAttributeW(SQLHSTMT stmt, SQLUSMALLINT column, SQLUSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length, void *number)
#else
SQLRETURN SQL_API SQLColAttributes(SQLHSTMT stmt, SQLUSMALLINT column, SQLUSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length, SQLLEN *number)
#endif
{
	SQLRETURN result;
	if (field == (UNIT == 2 ? SQL_DESC_COUNT : SQL_COLUMN_COUNT)) {
		*(SQLLEN *)number = 2;
		return SQL_SUCCESS;
	}
	if (field != (UNIT == 2 ? SQL_DESC_NAME : SQL_COLUMN_NAME))
		return complain(stmt, T("HYC00"), T("[Test] no such field"));
	result = say(T("pr\xe9nom"), out, room / UNIT, length);
	*length *= UNIT;
	return result;
}

SQLRETURN SQL_API SQLGetData(SQLHSTMT stmt, SQLUSMALLINT column, SQLSMALLINT type, SQLPOINTER out, SQLLEN room, SQLLEN *length)
{
	static const char *const names[] = {"Ann", "Bob", "Eve"};
	const thing *const self = stmt;
	if (column == 1) {
		*(SQLINTEGER *)out = self->row;
		*length = sizeof(SQLINTEGER);
	} else {
		lstrcpynA(out, names[self->row - 1], (int)room);
		*length = 3;
	}
	return SQL_SUCCESS;
}

SQLRETURN SQL_API F(SQLTables)(SQLHSTMT stmt, letter *catalog, SQLSMALLINT catalog_length, letter *schema, SQLSMALLINT schema_length, letter *table,
	SQLSMALLINT table_length, letter *type, SQLSMALLINT type_length)
{
	format(seen, T("%s|%s|%s|%d"), catalog ? catalog : T("-"), schema ? schema : T("-"), table, (int)type_length);
	return SQL_SUCCESS;
}

/* The setup library of the driver, which is the driver itself. */
BOOL WINAPI F(ConfigDSN)(HWND window, WORD request, const letter *driver, const letter *attributes)
{
	const letter *const source = attributes + 4;
	copy_text(seen, attributes, 200);
	if (request == ODBC_REMOVE_DSN)
		return F(SQLRemoveDSNFromIni)(source);
	if (request != ODBC_ADD_DSN || !F(SQLWriteDSNToIni)(source, driver))
		return FALSE;
	attributes += length_of(attributes) + 1;
	return F(SQLWritePrivateProfileString)(source, T("Place"), *attributes ? attributes : T("nowhere"), T("ODBC.INI"));
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved) { return TRUE; }
