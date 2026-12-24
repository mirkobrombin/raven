/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: the functions that ask a driver about its tables; each answers as a statement that was executed. */
#include "manager.h"

typedef struct {
	const void *text;
	SQLSMALLINT length;
} given_text;

/* Puts the texts of a call into the width of the driver; the lengths are checked here, so that drivers need not. */
static SQLRETURN pass_all(statement *self, const given_text *from, int count, passed *to, BOOL has, BOOL from_wide, BOOL to_wide)
{
	int index;
	if (!has)
		return fail(&self->base, NO_FUNCTION);
	for (index = 0; index < count; ++index)
		if (from[index].text && from[index].length < 0 && from[index].length != SQL_NTS)
			return fail(&self->base, BAD_LENGTH);
	for (index = 0; index < count; ++index) {
		if (!pass_text(&to[index], from[index].text, from[index].length, from_wide, to_wide)) {
			while (index--)
				drop_text(&to[index]);
			return fail(&self->base, NO_MEMORY);
		}
	}
	return SQL_SUCCESS;
}

static SQLRETURN leave_catalog(statement *self, SQLRETURN result, passed *texts, int count)
{
	while (count--)
		drop_text(&texts[count]);
	if (result != SQL_STILL_EXECUTING)
		self->prepared = FALSE;
	return leave_executed(self, result);
}

#define WITH(C, n) C *text##n, SQLSMALLINT length##n
#define FROM(n) {text##n, length##n}
#define SENT(n) texts[n].text, (SQLSMALLINT)texts[n].length

/* One body for both widths: `checks` refuses what the function does not know, `sent` is what the driver gets. */
#define BODY(name, from_wide, checks, sent, ...) \
{ \
	const given_text from[] = {__VA_ARGS__}; \
	enum { COUNT = ARRAYSIZE(from) }; \
	passed texts[COUNT]; \
	SQLRETURN result; \
	statement *const self = enter_idle(given, &result); \
	BOOL to_wide; \
	if (!self) \
		return result; \
	checks \
	to_wide = HAS_WIDE(self->base.driver, name); \
	if (!SQL_SUCCEEDED(result = pass_all(self, from, COUNT, texts, to_wide || HAS(self->base.driver, name), from_wide, to_wide))) \
		return result; \
	result = to_wide ? CALL_WIDE(self->base.driver, name) sent : CALL(self->base.driver, name) sent; \
	return leave_catalog(self, result, texts, COUNT); \
}
#define NOTHING
#define REFUSE(condition, trouble) if (condition) return fail(&self->base, trouble);

SQLRETURN SQL_API SQLTables(SQLHSTMT given, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2), WITH(SQLCHAR, 3))
BODY(SQLTables, FALSE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3)), FROM(0), FROM(1), FROM(2), FROM(3))
SQLRETURN SQL_API SQLTablesW(SQLHSTMT given, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2), WITH(SQLWCHAR, 3))
BODY(SQLTables, TRUE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3)), FROM(0), FROM(1), FROM(2), FROM(3))

SQLRETURN SQL_API SQLColumns(SQLHSTMT given, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2), WITH(SQLCHAR, 3))
BODY(SQLColumns, FALSE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3)), FROM(0), FROM(1), FROM(2), FROM(3))
SQLRETURN SQL_API SQLColumnsW(SQLHSTMT given, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2), WITH(SQLWCHAR, 3))
BODY(SQLColumns, TRUE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3)), FROM(0), FROM(1), FROM(2), FROM(3))

SQLRETURN SQL_API SQLColumnPrivileges(SQLHSTMT given, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2), WITH(SQLCHAR, 3))
BODY(SQLColumnPrivileges, FALSE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3)), FROM(0), FROM(1), FROM(2), FROM(3))
SQLRETURN SQL_API SQLColumnPrivilegesW(SQLHSTMT given, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2), WITH(SQLWCHAR, 3))
BODY(SQLColumnPrivileges, TRUE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3)), FROM(0), FROM(1), FROM(2), FROM(3))

SQLRETURN SQL_API SQLProcedureColumns(SQLHSTMT given, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2), WITH(SQLCHAR, 3))
BODY(SQLProcedureColumns, FALSE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3)), FROM(0), FROM(1), FROM(2), FROM(3))
SQLRETURN SQL_API SQLProcedureColumnsW(SQLHSTMT given, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2), WITH(SQLWCHAR, 3))
BODY(SQLProcedureColumns, TRUE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3)), FROM(0), FROM(1), FROM(2), FROM(3))

SQLRETURN SQL_API SQLProcedures(SQLHSTMT given, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2))
BODY(SQLProcedures, FALSE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2)), FROM(0), FROM(1), FROM(2))
SQLRETURN SQL_API SQLProceduresW(SQLHSTMT given, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2))
BODY(SQLProcedures, TRUE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2)), FROM(0), FROM(1), FROM(2))

SQLRETURN SQL_API SQLTablePrivileges(SQLHSTMT given, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2))
BODY(SQLTablePrivileges, FALSE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2)), FROM(0), FROM(1), FROM(2))
SQLRETURN SQL_API SQLTablePrivilegesW(SQLHSTMT given, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2))
BODY(SQLTablePrivileges, TRUE, NOTHING, (self->base.real, SENT(0), SENT(1), SENT(2)), FROM(0), FROM(1), FROM(2))

#define NO_TABLE(n) REFUSE(!text##n, BAD_NULL)

SQLRETURN SQL_API SQLPrimaryKeys(SQLHSTMT given, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2))
BODY(SQLPrimaryKeys, FALSE, NO_TABLE(2), (self->base.real, SENT(0), SENT(1), SENT(2)), FROM(0), FROM(1), FROM(2))
SQLRETURN SQL_API SQLPrimaryKeysW(SQLHSTMT given, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2))
BODY(SQLPrimaryKeys, TRUE, NO_TABLE(2), (self->base.real, SENT(0), SENT(1), SENT(2)), FROM(0), FROM(1), FROM(2))

SQLRETURN SQL_API SQLForeignKeys(SQLHSTMT given, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2), WITH(SQLCHAR, 3), WITH(SQLCHAR, 4), WITH(SQLCHAR, 5))
BODY(SQLForeignKeys, FALSE, REFUSE(!text2 && !text5, BAD_NULL), (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3), SENT(4), SENT(5)),
	FROM(0), FROM(1), FROM(2), FROM(3), FROM(4), FROM(5))
SQLRETURN SQL_API SQLForeignKeysW(SQLHSTMT given, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2), WITH(SQLWCHAR, 3), WITH(SQLWCHAR, 4),
	WITH(SQLWCHAR, 5))
BODY(SQLForeignKeys, TRUE, REFUSE(!text2 && !text5, BAD_NULL), (self->base.real, SENT(0), SENT(1), SENT(2), SENT(3), SENT(4), SENT(5)),
	FROM(0), FROM(1), FROM(2), FROM(3), FROM(4), FROM(5))

#define COLUMN_CHECKS NO_TABLE(2) REFUSE(type != SQL_BEST_ROWID && type != SQL_ROWVER, BAD_IDENTIFIER) REFUSE(scope > SQL_SCOPE_SESSION, BAD_SCOPE) \
	REFUSE(nullable > SQL_NULLABLE, BAD_NULLABLE)

SQLRETURN SQL_API SQLSpecialColumns(SQLHSTMT given, SQLUSMALLINT type, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2), SQLUSMALLINT scope,
	SQLUSMALLINT nullable)
BODY(SQLSpecialColumns, FALSE, COLUMN_CHECKS, (self->base.real, type, SENT(0), SENT(1), SENT(2), scope, nullable), FROM(0), FROM(1), FROM(2))
SQLRETURN SQL_API SQLSpecialColumnsW(SQLHSTMT given, SQLUSMALLINT type, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2), SQLUSMALLINT scope,
	SQLUSMALLINT nullable)
BODY(SQLSpecialColumns, TRUE, COLUMN_CHECKS, (self->base.real, type, SENT(0), SENT(1), SENT(2), scope, nullable), FROM(0), FROM(1), FROM(2))

#define STATISTICS_CHECKS NO_TABLE(2) REFUSE(unique > SQL_INDEX_ALL, BAD_UNIQUE) REFUSE(accuracy > SQL_ENSURE, BAD_ACCURACY)

SQLRETURN SQL_API SQLStatistics(SQLHSTMT given, WITH(SQLCHAR, 0), WITH(SQLCHAR, 1), WITH(SQLCHAR, 2), SQLUSMALLINT unique, SQLUSMALLINT accuracy)
BODY(SQLStatistics, FALSE, STATISTICS_CHECKS, (self->base.real, SENT(0), SENT(1), SENT(2), unique, accuracy), FROM(0), FROM(1), FROM(2))
SQLRETURN SQL_API SQLStatisticsW(SQLHSTMT given, WITH(SQLWCHAR, 0), WITH(SQLWCHAR, 1), WITH(SQLWCHAR, 2), SQLUSMALLINT unique, SQLUSMALLINT accuracy)
BODY(SQLStatistics, TRUE, STATISTICS_CHECKS, (self->base.real, SENT(0), SENT(1), SENT(2), unique, accuracy), FROM(0), FROM(1), FROM(2))

static SQLRETURN get_types(SQLHSTMT given, SQLSMALLINT type)
{
	SQLRETURN result;
	statement *const self = enter_idle(given, &result);
	if (!self)
		return result;
	if (!HAS_WIDE(self->base.driver, SQLGetTypeInfo) && !HAS(self->base.driver, SQLGetTypeInfo))
		return fail(&self->base, NO_FUNCTION);
	result = HAS_WIDE(self->base.driver, SQLGetTypeInfo) ? CALL_WIDE(self->base.driver, SQLGetTypeInfo)(self->base.real, type) :
		CALL(self->base.driver, SQLGetTypeInfo)(self->base.real, type);
	return leave_catalog(self, result, NULL, 0);
}

SQLRETURN SQL_API SQLGetTypeInfo(SQLHSTMT given, SQLSMALLINT type) { return get_types(given, type); }
SQLRETURN SQL_API SQLGetTypeInfoW(SQLHSTMT given, SQLSMALLINT type) { return get_types(given, type); }
