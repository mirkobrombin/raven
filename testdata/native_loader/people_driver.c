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

/* A number without the zeros at its end, so that equal ones are equal texts. */
static void trim_number(WCHAR *text)
{
	int length = lstrlenW(text), index;
	for (index = 0; text[index] && text[index] != '.'; ++index)
		;
	while (index < length && (text[length - 1] == '0' || text[length - 1] == '.')) {
		const BOOL point = text[length - 1] == '.';
		text[--length] = 0;
		if (point)
			break;
	}
}

/* The value of a parameter as the table keeps it; FALSE for none. */
static BOOL read_parameter(const parameter *from, int column, WCHAR *out)
{
	const SQLLEN length = from->length ? *from->length : SQL_NTS;
	if (!from->data || length == SQL_NULL_DATA)
		return FALSE;
	switch (from->c_type) {
	case SQL_C_SLONG: case SQL_C_LONG:
		wsprintfW(out, L"%d", *(const LONG *)from->data);
		return TRUE;
	case SQL_C_TYPE_TIMESTAMP: {
		const SQL_TIMESTAMP_STRUCT *const time = from->data;
		wsprintfW(out, L"%04d-%02d-%02d %02d:%02d:%02d", time->year, time->month, time->day, time->hour, time->minute, time->second);
		return TRUE;
	}
	case SQL_C_WCHAR:
		lstrcpynW(out, from->data, length == SQL_NTS ? 32 : min((int)(length / 2) + 1, 32));
		if (column == 2)
			trim_number(out);
		return TRUE;
	}
	lstrcpyW(out, L"what kind is this");
	return TRUE;
}

typedef struct {
	int column;
	BOOL there;
	WCHAR text[32];
} assignment;

/* Reads `"name" = ?`, `"name" = 4` and `"name" IS NULL` up to the end or to WHERE; the parameters go on where the last call left them. */
static int read_assignments(thing *self, const WCHAR **text, int *used, assignment *out)
{
	const WCHAR *at = *text;
	int count = 0, column, length;
	for (; *at && *at != ';' && !starts(at, L"WHERE "); ++at) {
		if (*at != '"')
			continue;
		for (column = 0; column < COLUMNS; ++column) {
			length = lstrlenW(names[column]);
			if (starts(at + 1, names[column]) && at[length + 1] == '"')
				break;
		}
		if (column == COLUMNS)
			break;
		at += length + 2;
		out[count].column = column;
		if (starts(at, L" = ") && at[3] >= '0' && at[3] <= '9') {
			for (length = 0; length < 31 && at[3 + length] >= '0' && at[3 + length] <= '9'; ++length)
				out[count].text[length] = at[3 + length];
			out[count].text[length] = 0;
			out[count].there = TRUE;
		} else {
			out[count].there = !starts(at, L" IS NULL") && read_parameter(self->parameters + (*used)++, column, out[count].text);
		}
		++count;
		--at;
	}
	*text = at;
	return count;
}

static BOOL fits(const person *one, const assignment *wanted, int count)
{
	int index;
	for (index = 0; index < count; ++index)
		if (one->there[wanted[index].column] != wanted[index].there || (wanted[index].there && lstrcmpW(one->text[wanted[index].column], wanted[index].text)))
			return FALSE;
	return one->used;
}

static void assign(person *to, const assignment *from, int count)
{
	int index;
	for (index = 0; index < count; ++index) {
		to->there[from[index].column] = from[index].there;
		lstrcpyW(to->text[from[index].column], from[index].there ? from[index].text : L"");
	}
}

static SQLRETURN run(thing *self, const WCHAR *text)
{
	assignment changes[COLUMNS], wanted[COLUMNS * 2];
	int change_count = 0, wanted_count = 0, used = 0, index;
	const WCHAR *at = text;
	self->gives = NO_ROWS;
	self->count = self->at = self->offset = self->affected = 0;
	self->rest = NULL;
	self->state[0] = 0;
	if (starts(text, L"{")) {
		LONG *const out = self->parameters[1].data;
		if (!self->parameters[0].data || !out)
			return complain(self, L"07002", L"[People] double what");
		*out = *(const LONG *)self->parameters[0].data * 2;
		if (self->parameters[1].length)
			*self->parameters[1].length = sizeof *out;
		return SQL_SUCCESS;
	}
	if (starts(text, L"SELECT @@IDENTITY")) {
		self->gives = IDENTITY;
		self->count = 1;
		return SQL_SUCCESS;
	}
	if (starts(text, L"INSERT INTO \"people\" (")) {
		person *one = NULL;
		at += 22;
		change_count = read_assignments(self, &at, &used, changes);
		for (index = 0; index < PEOPLE && !one; ++index)
			one = people[index].used ? NULL : people + index;
		if (!one)
			return complain(self, L"HY001", L"[People] the village is full");
		ZeroMemory(one, sizeof *one);
		assign(one, changes, change_count);
		if (!one->there[1])
			return complain(self, L"23000", L"[People] everyone has a name");
		one->used = one->there[0] = TRUE;
		wsprintfW(one->text[0], L"%d", ++last);
		self->affected = 1;
		return SQL_SUCCESS;
	}
	if (starts(text, L"UPDATE \"people\" SET ")) {
		at += 20;
		change_count = read_assignments(self, &at, &used, changes);
	} else if (starts(text, L"DELETE FROM \"people\"")) {
		at += 20;
	} else if (starts(text, L"SELECT ")) {
		self->gives = TABLE;
		for (; *at && *at != ';' && !starts(at, L"WHERE "); ++at)
			;
	} else {
		return complain(self, L"42000", L"[People] that is no statement");
	}
	at += *at == ' ';
	if (starts(at, L"WHERE ")) {
		at += 6;
		wanted_count = read_assignments(self, &at, &used, wanted);
	}
	for (index = 0; index < PEOPLE; ++index) {
		if (!fits(people + index, wanted, wanted_count))
			continue;
		if (self->gives == TABLE)
			self->rows[self->count++] = index;
		else if (change_count)
			assign(people + index, changes, change_count);
		else
			people[index].used = FALSE;
		++self->affected;
	}
	if (*at == ';') {
		for (++at; *at == ' '; ++at)
			;
		self->rest = *at ? at : NULL;
	}
	return self->gives || self->affected ? SQL_SUCCESS : SQL_NO_DATA;
}

SQLRETURN SQL_API SQLPrepareW(SQLHSTMT stmt, WCHAR *text, SQLINTEGER length)
{
	thing *const self = stmt;
	lstrcpynW(self->statement, text, length == SQL_NTS ? 400 : min(length + 1, 400));
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLExecute(SQLHSTMT stmt) { return run(stmt, ((thing *)stmt)->statement); }
SQLRETURN SQL_API SQLExecDirectW(SQLHSTMT stmt, WCHAR *text, SQLINTEGER length)
{
	SQLPrepareW(stmt, text, length);
	return SQLExecute(stmt);
}
SQLRETURN SQL_API SQLMoreResults(SQLHSTMT stmt)
{
	thing *const self = stmt;
	return self->rest ? run(self, self->rest) : SQL_NO_DATA;
}
SQLRETURN SQL_API SQLBindParameter(SQLHSTMT stmt, SQLUSMALLINT number, SQLSMALLINT direction, SQLSMALLINT c_type, SQLSMALLINT type, SQLULEN size,
	SQLSMALLINT digits, SQLPOINTER data, SQLLEN room, SQLLEN *length)
{
	const parameter given = {c_type, data, length};
	if (!number || number > PARAMETERS)
		return complain(stmt, L"07009", L"[People] too many");
	((thing *)stmt)->parameters[number - 1] = given;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLNumParams(SQLHSTMT stmt, SQLSMALLINT *count)
{
	const WCHAR *at = ((thing *)stmt)->statement;
	for (*count = 0; *at; ++at)
		*count += *at == '?';
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLRowCount(SQLHSTMT stmt, SQLLEN *count)
{
	*count = ((thing *)stmt)->affected;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLCancel(SQLHSTMT stmt) { return SQL_SUCCESS; }
SQLRETURN SQL_API SQLCloseCursor(SQLHSTMT stmt)
{
	((thing *)stmt)->gives = NO_ROWS;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLFreeStmt(SQLHSTMT stmt, SQLUSMALLINT option)
{
	if (option == SQL_DROP)
		return SQLFreeHandle(SQL_HANDLE_STMT, stmt);
	if (option == SQL_RESET_PARAMS)
		ZeroMemory(((thing *)stmt)->parameters, sizeof ((thing *)stmt)->parameters);
	return option == SQL_CLOSE ? SQLCloseCursor(stmt) : SQL_SUCCESS;
}
SQLRETURN SQL_API SQLSetStmtAttrW(SQLHSTMT stmt, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length) { return SQL_SUCCESS; }
SQLRETURN SQL_API SQLGetStmtAttrW(SQLHSTMT stmt, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	/* The statement stands in for its own descriptors. */
	*(SQLHANDLE *)out = stmt;
	return SQL_SUCCESS;
}

/* The columns of the lists about the table, as far as ODBC lays them down. */
static const WCHAR *const lists[][12] = {
	{L"TABLE_CAT", L"TABLE_SCHEM", L"TABLE_NAME", L"TABLE_TYPE", L"REMARKS"},
	{L"TABLE_CAT", L"TABLE_SCHEM", L"TABLE_NAME", L"COLUMN_NAME", L"DATA_TYPE", L"TYPE_NAME", L"COLUMN_SIZE", L"BUFFER_LENGTH", L"DECIMAL_DIGITS",
		L"NUM_PREC_RADIX", L"NULLABLE", L"REMARKS"},
	{L"TABLE_CAT", L"TABLE_SCHEM", L"TABLE_NAME", L"COLUMN_NAME", L"KEY_SEQ", L"PK_NAME"},
};
static const int widths[] = {5, 12, 6};

/* The value of the current row, or NULL. */
static const WCHAR *cell(const thing *self, int column)
{
	static WCHAR made[NOTE + 1];
	const int row = self->at - 1;
	const WCHAR *const id = names[row < COLUMNS ? row : 0];
	int index;
	switch (self->gives) {
	case IDENTITY:
		wsprintfW(made, L"%d", last);
		return made;
	case TABLES_LIST: return column == 2 ? L"people" : column == 3 ? L"TABLE" : NULL;
	case KEYS_LIST: return column == 2 ? L"people" : column == 3 ? L"id" : column == 4 ? L"1" : NULL;
	case COLUMNS_LIST:
		if (column == 2 || column == 3)
			return column == 2 ? L"people" : id;
		if (column != 4 && column != 6 && column != 10)
			return NULL;
		wsprintfW(made, L"%d", column == 4 ? types[row] : column == 6 ? (int)sizes[row] : row > 1);
		return made;
	}
	if (!people[self->rows[row]].there[column])
		return NULL;
	if (column < 4)
		return people[self->rows[row]].text[column];
	for (index = 0; index < NOTE; ++index)
		made[index] = (WCHAR)('a' + index % 26);
	made[NOTE] = 0;
	return made;
}

SQLRETURN SQL_API SQLTablesW(SQLHSTMT stmt, WCHAR *catalog, SQLSMALLINT catalog_length, WCHAR *schema, SQLSMALLINT schema_length, WCHAR *table,
	SQLSMALLINT table_length, WCHAR *type, SQLSMALLINT type_length)
{
	thing *const self = stmt;
	self->gives = TABLES_LIST;
	self->count = 1;
	self->at = 0;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLColumnsW(SQLHSTMT stmt, WCHAR *catalog, SQLSMALLINT catalog_length, WCHAR *schema, SQLSMALLINT schema_length, WCHAR *table,
	SQLSMALLINT table_length, WCHAR *column, SQLSMALLINT column_length)
{
	SQLTablesW(stmt, NULL, 0, NULL, 0, NULL, 0, NULL, 0);
	((thing *)stmt)->gives = COLUMNS_LIST;
	((thing *)stmt)->count = COLUMNS;
	return SQL_SUCCESS;
}
SQLRETURN SQL_API SQLPrimaryKeysW(SQLHSTMT stmt, WCHAR *catalog, SQLSMALLINT catalog_length, WCHAR *schema, SQLSMALLINT schema_length, WCHAR *table,
	SQLSMALLINT table_length)
{
	SQLTablesW(stmt, NULL, 0, NULL, 0, NULL, 0, NULL, 0);
	((thing *)stmt)->gives = KEYS_LIST;
	return SQL_SUCCESS;
}

SQLRETURN SQL_API SQLFetch(SQLHSTMT stmt)
{
	thing *const self = stmt;
	self->offset = 0;
	return self->at < self->count ? ++self->at, SQL_SUCCESS : SQL_NO_DATA;
}

SQLRETURN SQL_API SQLNumResultCols(SQLHSTMT stmt, SQLSMALLINT *count)
{
	const int gives = ((thing *)stmt)->gives;
	*count = (SQLSMALLINT)(gives == NO_ROWS ? 0 : gives == TABLE ? COLUMNS : gives == IDENTITY ? 1 : widths[gives - TABLES_LIST]);
	return SQL_SUCCESS;
}

SQLRETURN SQL_API SQLDescribeColW(SQLHSTMT stmt, SQLUSMALLINT column, WCHAR *name, SQLSMALLINT room, SQLSMALLINT *length, SQLSMALLINT *type, SQLULEN *size,
	SQLSMALLINT *digits, SQLSMALLINT *nullable)
{
	const int gives = ((thing *)stmt)->gives, index = column - 1;
	*type = gives == TABLE ? types[index] : gives == IDENTITY ? SQL_INTEGER : SQL_WVARCHAR;
	*size = gives == TABLE ? sizes[index] : gives == IDENTITY ? 10 : 128;
	*digits = gives == TABLE && index == 2 ? 2 : 0;
	*nullable = gives == TABLE && index < 2 ? SQL_NO_NULLS : SQL_NULLABLE;
	return say(gives == TABLE ? names[index] : gives == IDENTITY ? L"" : lists[gives - TABLES_LIST][index], name, room, length);
}

SQLRETURN SQL_API SQLColAttributeW(SQLHSTMT stmt, SQLUSMALLINT column, SQLUSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length, void *number)
{
	const BOOL own = ((thing *)stmt)->gives == TABLE;
	const WCHAR *text = L"";
	switch (field) {
	case SQL_DESC_UNSIGNED: *(SQLLEN *)number = SQL_FALSE; return SQL_SUCCESS;
	case SQL_DESC_UPDATABLE: *(SQLLEN *)number = own && column > 1 ? SQL_ATTR_WRITE : SQL_ATTR_READONLY; return SQL_SUCCESS;
	case SQL_DESC_AUTO_UNIQUE_VALUE: *(SQLLEN *)number = own && column == 1; return SQL_SUCCESS;
	case SQL_DESC_BASE_COLUMN_NAME: text = own ? names[column - 1] : L""; break;
	case SQL_DESC_BASE_TABLE_NAME: text = own ? L"people" : L""; break;
	case SQL_DESC_SCHEMA_NAME: case SQL_DESC_CATALOG_NAME: break;
	default: return complain(stmt, L"HYC00", L"[People] no such field");
	}
	say(text, out, room / 2, length);
	*length *= 2;
	return SQL_SUCCESS;
}

static SQLUSMALLINT digits_at(const WCHAR *text, int count)
{
	SQLUSMALLINT value = 0;
	for (; count; --count)
		value = (SQLUSMALLINT)(value * 10 + *text++ - '0');
	return value;
}

SQLRETURN SQL_API SQLGetData(SQLHSTMT stmt, SQLUSMALLINT column, SQLSMALLINT type, SQLPOINTER out, SQLLEN room, SQLLEN *length)
{
	thing *const self = stmt;
	const WCHAR *const text = cell(self, column - 1);
	/* Each column starts from its beginning; a long one goes on where it stopped. */
	const int from = self->offset >> 16 == column ? self->offset & 0xffff : 0;
	if (!text) {
		*length = SQL_NULL_DATA;
		return SQL_SUCCESS;
	}
	if (type == SQL_C_SLONG || type == SQL_C_LONG) {
		int value = 0, index;
		for (index = 0; text[index]; ++index)
			value = value * 10 + text[index] - '0';
		*(LONG *)out = value;
		*length = sizeof(LONG);
		return SQL_SUCCESS;
	}
	if (type == SQL_C_TYPE_TIMESTAMP) {
		const SQL_TIMESTAMP_STRUCT time = {(SQLSMALLINT)digits_at(text, 4), digits_at(text + 5, 2), digits_at(text + 8, 2), digits_at(text + 11, 2),
			digits_at(text + 14, 2), digits_at(text + 17, 2), 0};
		CopyMemory(out, &time, sizeof time);
		*length = sizeof time;
		return SQL_SUCCESS;
	}
	if (type != SQL_C_WCHAR)
		return complain(self, L"07006", L"[People] no such type");
	if (from && !text[from])
		return SQL_NO_DATA;
	lstrcpynW(out, text + from, (int)(room / 2));
	*length = (SQLLEN)lstrlenW(text + from) * 2;
	self->offset = column << 16 | (from + min(lstrlenW(text + from), (int)(room / 2) - 1));
	return *length < room ? SQL_SUCCESS : SQL_SUCCESS_WITH_INFO;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved) { return TRUE; }
