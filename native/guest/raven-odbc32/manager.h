/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: the driver manager of ODBC. Programs call it, it loads the driver of the data source and hands each call on in the
 * width of text that the driver speaks. */
#ifndef RAVEN_ODBC32_MANAGER_H
#define RAVEN_ODBC32_MANAGER_H

/* The public headers give some ANSI functions narrower numbers than the library has; the ANSI names are aliases in odbc32.def. */
#define SQLDescribeColA header_SQLDescribeColA
#define SQLGetDescRecA header_SQLGetDescRecA
#define SQLDescribeParamA header_SQLDescribeParamA
#define SQLColAttributeA header_SQLColAttributeA
#define ODBCVER 0x0380
#include <windows.h>
#include <sql.h>
#include <sqlext.h>
#include <sqlucode.h>

/* Each function of a driver and its number for SQLGetFunctions. The second list has the ones with text, which a driver may have in two widths. */
#define PLAIN_FUNCTIONS(X) \
	X(SQLAllocConnect, 1) X(SQLAllocEnv, 2) X(SQLAllocStmt, 3) X(SQLBindCol, 4) X(SQLCancel, 5) X(SQLDisconnect, 9) X(SQLExecute, 12) \
	X(SQLFetch, 13) X(SQLFreeConnect, 14) X(SQLFreeEnv, 15) X(SQLFreeStmt, 16) X(SQLNumResultCols, 18) X(SQLRowCount, 20) X(SQLSetParam, 22) \
	X(SQLTransact, 23) X(SQLBulkOperations, 24) X(SQLGetData, 43) X(SQLGetFunctions, 44) X(SQLGetStmtOption, 46) X(SQLParamData, 48) \
	X(SQLPutData, 49) X(SQLSetStmtOption, 51) X(SQLDescribeParam, 58) X(SQLExtendedFetch, 59) X(SQLMoreResults, 61) X(SQLNumParams, 63) \
	X(SQLParamOptions, 64) X(SQLSetPos, 68) X(SQLSetScrollOptions, 69) X(SQLBindParameter, 72) X(SQLAllocHandle, 1001) X(SQLBindParam, 1002) \
	X(SQLCloseCursor, 1003) X(SQLCopyDesc, 1004) X(SQLEndTran, 1005) X(SQLFreeHandle, 1006) X(SQLGetEnvAttr, 1012) X(SQLSetDescRec, 1018) \
	X(SQLSetEnvAttr, 1019) X(SQLFetchScroll, 1021) X(SQLCancelHandle, 1550) X(SQLCompleteAsync, 1551)
#define TEXT_FUNCTIONS(X) \
	X(SQLColAttributes, 6) X(SQLConnect, 7) X(SQLDescribeCol, 8) X(SQLError, 10) X(SQLExecDirect, 11) X(SQLGetCursorName, 17) X(SQLPrepare, 19) \
	X(SQLSetCursorName, 21) X(SQLColumns, 40) X(SQLDriverConnect, 41) X(SQLGetConnectOption, 42) X(SQLGetInfo, 45) X(SQLGetTypeInfo, 47) \
	X(SQLSetConnectOption, 50) X(SQLSpecialColumns, 52) X(SQLStatistics, 53) X(SQLTables, 54) X(SQLBrowseConnect, 55) X(SQLColumnPrivileges, 56) \
	X(SQLForeignKeys, 60) X(SQLNativeSql, 62) X(SQLPrimaryKeys, 65) X(SQLProcedureColumns, 66) X(SQLProcedures, 67) X(SQLTablePrivileges, 70) \
	X(SQLColAttribute, 6) X(SQLGetConnectAttr, 1007) X(SQLGetDescField, 1008) X(SQLGetDescRec, 1009) X(SQLGetDiagField, 1010) \
	X(SQLGetDiagRec, 1011) X(SQLGetStmtAttr, 1014) X(SQLSetConnectAttr, 1016) X(SQLSetDescField, 1017) X(SQLSetStmtAttr, 1020)

#define NUMBERED(name, id) at_##name,
enum { PLAIN_FUNCTIONS(NUMBERED) TEXT_FUNCTIONS(NUMBERED) FUNCTIONS };
#undef NUMBERED

typedef struct driver {
	struct driver *next;
	HMODULE library;
	LONG uses;
	/* Whether the driver speaks UTF-16, and which functions it has in each width. */
	BOOL wide;
	FARPROC narrow_one[FUNCTIONS], wide_one[FUNCTIONS];
	WCHAR path[MAX_PATH];
} driver;

#define HAS(driver, name) ((driver)->narrow_one[at_##name] != NULL)
#define HAS_WIDE(driver, name) ((driver)->wide_one[at_##name] != NULL)
#define CALL(driver, name) ((__typeof__(&name))(void *)(driver)->narrow_one[at_##name])
#define CALL_WIDE(driver, name) ((__typeof__(&name##W))(void *)(driver)->wide_one[at_##name])

/* What the manager itself has to say about the last call. */
enum trouble {
	NO_FUNCTION, NO_SOURCE, NOT_LOADED, NO_DRIVER_ENVIRONMENT, NO_DRIVER_CONNECTION, NO_SET, NO_NAME, DIALOG_FAILED, NAME_TOO_LONG, SEQUENCE, NO_MEMORY,
	NOT_CONNECTED, CONNECTED, BAD_CURSOR_STATE, BAD_NULL, BAD_LENGTH, BAD_OPTION, BAD_VALUE, BAD_TYPE, BAD_COMPLETION, BAD_DIRECTION, BAD_ATTRIBUTE,
	CUT_TEXT, BAD_VERSION, BAD_INDEX, BAD_IDENTIFIER, BAD_SCOPE, BAD_NULLABLE, BAD_UNIQUE, BAD_ACCURACY, BAD_INFORMATION, NOT_IMPLEMENTED, BAD_FETCH, NO_FILE_SOURCE,
};

enum { NOTES = 4, HANDLE_MARK = 0x4342444f };

typedef struct handle {
	DWORD mark;
	SQLSMALLINT kind;
	/* The driver of the handle and what the driver calls it, once there is one. */
	driver *driver;
	SQLHANDLE real;
	/* What the last call returned, and what the manager said of it. */
	SQLRETURN last;
	int said;
	BYTE notes[NOTES];
	/* The records that SQLError has given out already. */
	int told;
	/* What a driver of ODBC 2 had to say, which it says only once. */
	struct record *records;
	BOOL asked;
} handle;

typedef struct record {
	struct record *next;
	WCHAR state[6];
	SQLINTEGER native;
	WCHAR text[SQL_MAX_MESSAGE_LENGTH];
} record;

/* The environment that a driver has for one of ours, which the connections with that driver share. */
typedef struct service {
	struct service *next;
	driver *driver;
	SQLHANDLE real;
	LONG uses;
} service;

typedef struct {
	handle base;
	SQLUINTEGER version, pooling, match;
	struct connection *connections;
	service *services;
	/* Where SQLDataSources and SQLDrivers are. */
	int source, sources, kind;
} environment;

/* An attribute set before there was a driver to give it to. */
typedef struct saved {
	struct saved *next;
	SQLINTEGER attribute, length;
	SQLPOINTER value;
	/* In UTF-16, when the value is a text. */
	WCHAR *text;
} saved;

typedef struct connection {
	handle base;
	struct connection *next;
	environment *home;
	service *service;
	BOOL connected, browsing;
	saved *attributes;
	struct statement *statements;
	struct descriptor *descriptors;
	SQLUINTEGER trace, cursors;
	WCHAR *trace_file;
} connection;

typedef struct descriptor {
	handle base;
	struct descriptor *next;
	connection *line;
	/* Whether it belongs to a statement, which frees it. */
	BOOL owned;
} descriptor;

enum progress { ALLOCATED, PREPARED, EXECUTED, FETCHED, NEEDS_DATA };

typedef struct statement {
	handle base;
	struct statement *next;
	connection *line;
	enum progress progress;
	BOOL prepared;
	/* The descriptors that the driver made with it: application row and parameter, implementation row and parameter. */
	descriptor *parts[4];
	/* What a driver of ODBC 2 is only told with each fetch: the rows of one, and where their count and their states go. */
	SQLULEN rowset, *fetched;
	SQLUSMALLINT *states;
} statement;

void *take_memory(SIZE_T size);
void free_memory(void *memory);
extern CRITICAL_SECTION list_lock;

/* text.c */
WCHAR *widen(const void *text, SQLINTEGER length, BOOL wide);
WCHAR *copy_wide(const WCHAR *text);
/* A text on its way to a driver of the other width; the lengths count characters, or bytes where the function does. */
typedef struct {
	void *text;
	SQLINTEGER length;
	void *made;
} passed;
BOOL pass_text(passed *self, const void *text, SQLINTEGER length, BOOL from_wide, BOOL to_wide);
void drop_text(passed *self);
/* A text on its way back: the driver writes into `at`, of `room` characters. */
typedef struct {
	void *at;
	SQLINTEGER room;
	void *made;
} awaited;
BOOL await_text(awaited *self, void *out, SQLINTEGER room, BOOL from_wide, BOOL to_wide);
/* Gives the program what the driver wrote; returns the length in characters of the program's width, and FALSE in `whole` when it was cut. */
SQLINTEGER give_text(awaited *self, void *out, SQLINTEGER room, SQLINTEGER length, BOOL to_wide, BOOL *whole);
SQLINTEGER put_text(const WCHAR *text, void *out, SQLINTEGER room, BOOL wide, BOOL *whole);

/* driver.c */
driver *load_driver(const WCHAR *path);
void leave_driver(driver *self);

/* diagnose.c */
SQLRETURN fail(handle *self, enum trouble what);
SQLRETURN warn(handle *self, enum trouble what);
SQLRETURN leave(handle *self, SQLRETURN result);
void clear_notes(handle *self);

/* handles.c */
void *enter(SQLHANDLE given, SQLSMALLINT kind);
/* A connection or a statement with a driver behind it. */
connection *enter_line(SQLHANDLE given);
statement *enter_statement(SQLHANDLE given);
descriptor *enter_descriptor(SQLHANDLE given);
SQLRETURN allocate_real(driver *what, SQLSMALLINT kind, SQLHANDLE from, SQLHANDLE *out);
SQLRETURN free_real(driver *what, SQLSMALLINT kind, SQLHANDLE real);
void forget_children(connection *self);
descriptor *part_of(statement *self, int which, SQLHANDLE real);

/* connect.c */
void end_line(connection *self);

/* attributes.c */
void apply_saved(connection *self);
void drop_saved(connection *self);

/* statement.c */
/* The statement of a call that begins with it, unless it waits for data of the program. */
statement *enter_idle(SQLHSTMT given, SQLRETURN *refused);
SQLRETURN leave_executed(statement *self, SQLRETURN result);

/* sources.c: the lists of the registry. */
BOOL driver_of_source(const WCHAR *source, WCHAR *path, DWORD size);
BOOL driver_by_name(const WCHAR *name, WCHAR *path, DWORD size);

/* choose.c */
BOOL choose_source(HWND owner, WCHAR *out, DWORD size, BOOL *failed);

#endif
