/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: what went wrong, said by the manager or by the driver. */
#include "manager.h"

/* The state for programs of ODBC 3, the one for programs of ODBC 2, and the text. */
static const struct {
	const WCHAR *state, *old_state, *text;
} troubles[] = {
	[NO_FUNCTION] = {L"IM001", L"IM001", L"Driver does not support this function"},
	[NO_SOURCE] = {L"IM002", L"IM002", L"Data source name not found and no default driver specified"},
	[NOT_LOADED] = {L"IM003", L"IM003", L"Specified driver could not be loaded"},
	[NO_DRIVER_ENVIRONMENT] = {L"IM004", L"IM004", L"Driver's SQLAllocHandle on SQL_HANDLE_ENV failed"},
	[NO_DRIVER_CONNECTION] = {L"IM005", L"IM005", L"Driver's SQLAllocHandle on SQL_HANDLE_DBC failed"},
	[NO_SET] = {L"IM006", L"IM006", L"Driver's SQLSetConnectAttr failed"},
	[NO_NAME] = {L"IM007", L"IM007", L"No data source or driver specified; dialog prohibited"},
	[DIALOG_FAILED] = {L"IM008", L"IM008", L"Dialog failed"},
	[NAME_TOO_LONG] = {L"IM010", L"IM010", L"Data source name too long"},
	[SEQUENCE] = {L"HY010", L"S1010", L"Function sequence error"},
	[NO_MEMORY] = {L"HY001", L"S1001", L"Memory allocation error"},
	[NOT_CONNECTED] = {L"08003", L"08003", L"Connection not open"},
	[CONNECTED] = {L"08002", L"08002", L"Connection name in use"},
	[BAD_CURSOR_STATE] = {L"24000", L"24000", L"Invalid cursor state"},
	[BAD_NULL] = {L"HY009", L"S1009", L"Invalid use of null pointer"},
	[BAD_LENGTH] = {L"HY090", L"S1090", L"Invalid string or buffer length"},
	[BAD_OPTION] = {L"HY092", L"S1092", L"Invalid attribute/option identifier"},
	[BAD_VALUE] = {L"HY024", L"S1009", L"Invalid attribute value"},
	[BAD_TYPE] = {L"HY092", L"S1092", L"Invalid handle type"},
	[BAD_COMPLETION] = {L"HY110", L"S1110", L"Invalid driver completion"},
	[BAD_DIRECTION] = {L"HY103", L"S1103", L"Invalid retrieval code"},
	[BAD_ATTRIBUTE] = {L"HY011", L"S1011", L"Attribute cannot be set now"},
	[CUT_TEXT] = {L"01004", L"01004", L"String data, right truncated"},
	[BAD_VERSION] = {L"HY010", L"S1010", L"The version of ODBC was not set before the connection"},
	[BAD_INDEX] = {L"07009", L"S1002", L"Invalid descriptor index"},
	[BAD_IDENTIFIER] = {L"HY097", L"S1097", L"Column type out of range"},
	[BAD_SCOPE] = {L"HY098", L"S1098", L"Scope type out of range"},
	[BAD_NULLABLE] = {L"HY099", L"S1099", L"Nullable type out of range"},
	[BAD_UNIQUE] = {L"HY100", L"S1100", L"Uniqueness option type out of range"},
	[BAD_ACCURACY] = {L"HY101", L"S1101", L"Accuracy option type out of range"},
	[BAD_INFORMATION] = {L"HY096", L"S1096", L"Information type out of range"},
	[NOT_IMPLEMENTED] = {L"HYC00", L"S1C00", L"Optional feature not implemented"},
	[BAD_FETCH] = {L"HY106", L"S1106", L"Fetch type out of range"},
	[NO_FILE_SOURCE] = {L"IM014", L"IM014", L"Invalid name of File DSN"},
};

/* States of ODBC 2 that ODBC 3 names otherwise; the ones that begin with S1 begin with HY. */
static const struct {
	const WCHAR *old_state, *state;
} renamed[] = {
	{L"01S03", L"01001"}, {L"01S04", L"01001"}, {L"22003", L"HY019"}, {L"22005", L"22018"}, {L"22008", L"22007"}, {L"24000", L"07005"}, {L"37000", L"42000"},
	{L"70100", L"HY018"}, {L"S0001", L"42S01"}, {L"S0002", L"42S02"}, {L"S0011", L"42S11"}, {L"S0012", L"42S12"}, {L"S0021", L"42S21"}, {L"S0022", L"42S22"},
	{L"S0023", L"42S23"}, {L"S1009", L"HY024"}, {L"S1093", L"07009"}, {L"S1002", L"07009"},
};

static BOOL is_old_program(const handle *self)
{
	const environment *home = NULL;
	switch (self->kind) {
	case SQL_HANDLE_ENV: home = (const environment *)self; break;
	case SQL_HANDLE_DBC: home = ((const connection *)self)->home; break;
	case SQL_HANDLE_STMT: home = ((const statement *)self)->line->home; break;
	case SQL_HANDLE_DESC: home = ((const descriptor *)self)->line->home; break;
	}
	return home && home->version == SQL_OV_ODBC2;
}

void clear_notes(handle *self)
{
	record *one;
	while ((one = self->records)) {
		self->records = one->next;
		free_memory(one);
	}
	self->asked = FALSE;
	self->said = self->told = 0;
}

SQLRETURN leave(handle *self, SQLRETURN result) { return self->last = result; }

static void note(handle *self, enum trouble what)
{
	if (self->said < NOTES)
		self->notes[self->said++] = (BYTE)what;
}

SQLRETURN fail(handle *self, enum trouble what)
{
	note(self, what);
	return leave(self, SQL_ERROR);
}

SQLRETURN warn(handle *self, enum trouble what)
{
	note(self, what);
	return leave(self, SQL_SUCCESS_WITH_INFO);
}

/* One record of SQLError of an ODBC 2 driver, in UTF-16 and with the state of ODBC 3. */
static BOOL ask_old(handle *self, record *out)
{
	SQLHANDLE env = SQL_NULL_HENV, dbc = SQL_NULL_HDBC, stmt = SQL_NULL_HSTMT;
	SQLSMALLINT length = 0;
	SQLRETURN result;
	int index;
	switch (self->kind) {
	case SQL_HANDLE_ENV: env = self->real; break;
	case SQL_HANDLE_DBC: dbc = self->real; break;
	default: stmt = self->real; break;
	}
	if (HAS_WIDE(self->driver, SQLError)) {
		result = CALL_WIDE(self->driver, SQLError)(env, dbc, stmt, out->state, &out->native, out->text, ARRAYSIZE(out->text), &length);
	} else {
		char state[6] = "", text[SQL_MAX_MESSAGE_LENGTH] = "";
		if (!HAS(self->driver, SQLError))
			return FALSE;
		result = CALL(self->driver, SQLError)(env, dbc, stmt, (SQLCHAR *)state, &out->native, (SQLCHAR *)text, sizeof text, &length);
		MultiByteToWideChar(CP_ACP, 0, state, -1, out->state, ARRAYSIZE(out->state));
		MultiByteToWideChar(CP_ACP, 0, text, -1, out->text, ARRAYSIZE(out->text));
	}
	if (!SQL_SUCCEEDED(result))
		return FALSE;
	if (!is_old_program(self)) {
		for (index = 0; index < (int)ARRAYSIZE(renamed); ++index)
			if (!lstrcmpW(renamed[index].old_state, out->state))
				break;
		if (index < (int)ARRAYSIZE(renamed))
			lstrcpyW(out->state, renamed[index].state);
		else if (out->state[0] == 'S' && out->state[1] == '1')
			out->state[0] = 'H', out->state[1] = 'Y';
	}
	return TRUE;
}

static BOOL is_old_driver(const handle *self) { return !HAS(self->driver, SQLGetDiagRec) && !HAS_WIDE(self->driver, SQLGetDiagRec); }

static void ask_all_old(handle *self)
{
	record **link = &self->records;
	if (self->asked)
		return;
	self->asked = TRUE;
	for (;;) {
		record *const one = take_memory(sizeof *one);
		if (!one || !ask_old(self, one)) {
			free_memory(one);
			return;
		}
		*link = one;
		link = &one->next;
	}
}

static record *old_record(handle *self, int number)
{
	record *one;
	ask_all_old(self);
	for (one = self->records; one && --number; one = one->next)
		;
	return one;
}

/* The handle that a program asks about, without forgetting what the last call on it left. */
static handle *look_at(SQLSMALLINT kind, SQLHANDLE given)
{
	handle *const self = given;
	return self && self->mark == HANDLE_MARK && self->kind == kind ? self : NULL;
}

/* A record of the manager or, past them, of the driver; `room` and what `length` gets count characters. */
static SQLRETURN tell(handle *self, int number, void *state, SQLINTEGER *native, void *text, int room, SQLSMALLINT *length, BOOL wide)
{
	const WCHAR *said_state, *said_text;
	WCHAR made[160];
	SQLINTEGER said_native = 0;
	BOOL whole;
	int size;
	if (number > self->said && self->driver && self->real) {
		number -= self->said;
		if (!is_old_driver(self)) {
			const BOOL driver_wide = HAS_WIDE(self->driver, SQLGetDiagRec);
			WCHAR code[6] = L"";
			SQLSMALLINT written = 0;
			SQLRETURN result;
			awaited back;
			if (!await_text(&back, text, room, wide, driver_wide))
				return SQL_ERROR;
			if (driver_wide)
				result = CALL_WIDE(self->driver, SQLGetDiagRec)(self->kind, self->real, (SQLSMALLINT)number, code, native, back.at, (SQLSMALLINT)back.room, &written);
			else
				result = CALL(self->driver, SQLGetDiagRec)(self->kind, self->real, (SQLSMALLINT)number, (SQLCHAR *)code, native, back.at, (SQLSMALLINT)back.room, &written);
			if (!SQL_SUCCEEDED(result)) {
				free_memory(back.made);
				return result;
			}
			size = give_text(&back, text, room, written, wide, &whole);
			if (length)
				*length = (SQLSMALLINT)size;
			if (state && driver_wide)
				put_text(code, state, 6, wide, &whole);
			else if (state && wide)
				MultiByteToWideChar(CP_ACP, 0, (char *)code, -1, state, 6);
			else if (state)
				lstrcpynA(state, (char *)code, 6);
			return text && size >= room ? SQL_SUCCESS_WITH_INFO : result;
		}
		{
			const record *const one = old_record(self, number);
			if (!one)
				return SQL_NO_DATA;
			said_state = one->state;
			said_text = one->text;
			said_native = one->native;
		}
	} else {
		if (number > self->said)
			return SQL_NO_DATA;
		said_state = is_old_program(self) ? troubles[self->notes[number - 1]].old_state : troubles[self->notes[number - 1]].state;
		lstrcpyW(made, L"[Microsoft][ODBC Driver Manager] ");
		lstrcatW(made, troubles[self->notes[number - 1]].text);
		said_text = made;
	}
	if (state)
		put_text(said_state, state, 6, wide, &whole);
	if (native)
		*native = said_native;
	size = put_text(said_text, text, room, wide, &whole);
	if (length)
		*length = (SQLSMALLINT)size;
	return whole ? SQL_SUCCESS : SQL_SUCCESS_WITH_INFO;
}

static SQLRETURN get_record(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT number, void *state, SQLINTEGER *native, void *text, SQLSMALLINT room,
	SQLSMALLINT *length, BOOL wide)
{
	handle *const self = look_at(kind, given);
	if (!self)
		return SQL_INVALID_HANDLE;
	return number <= 0 || room < 0 ? SQL_ERROR : tell(self, number, state, native, text, room, length, wide);
}

SQLRETURN SQL_API SQLGetDiagRec(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT number, SQLCHAR *state, SQLINTEGER *native, SQLCHAR *text, SQLSMALLINT room,
	SQLSMALLINT *length)
{
	return get_record(kind, given, number, state, native, text, room, length, FALSE);
}

SQLRETURN SQL_API SQLGetDiagRecW(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT number, SQLWCHAR *state, SQLINTEGER *native, SQLWCHAR *text, SQLSMALLINT room,
	SQLSMALLINT *length)
{
	return get_record(kind, given, number, state, native, text, room, length, TRUE);
}

/* Each call gives out the next record of the innermost handle. */
static SQLRETURN next_error(SQLHENV env, SQLHDBC dbc, SQLHSTMT stmt, void *state, SQLINTEGER *native, void *text, SQLSMALLINT room, SQLSMALLINT *length, BOOL wide)
{
	handle *const self = stmt ? look_at(SQL_HANDLE_STMT, stmt) : dbc ? look_at(SQL_HANDLE_DBC, dbc) : look_at(SQL_HANDLE_ENV, env);
	SQLRETURN result;
	if (!self)
		return SQL_INVALID_HANDLE;
	result = tell(self, self->told + 1, state, native, text, room, length, wide);
	if (SQL_SUCCEEDED(result)) {
		++self->told;
		return result;
	}
	if (state)
		put_text(L"00000", state, 6, wide, &(BOOL){0});
	if (length)
		*length = 0;
	return result;
}

SQLRETURN SQL_API SQLError(SQLHENV env, SQLHDBC dbc, SQLHSTMT stmt, SQLCHAR *state, SQLINTEGER *native, SQLCHAR *text, SQLSMALLINT room, SQLSMALLINT *length)
{
	return next_error(env, dbc, stmt, state, native, text, room, length, FALSE);
}

SQLRETURN SQL_API SQLErrorW(SQLHENV env, SQLHDBC dbc, SQLHSTMT stmt, SQLWCHAR *state, SQLINTEGER *native, SQLWCHAR *text, SQLSMALLINT room, SQLSMALLINT *length)
{
	return next_error(env, dbc, stmt, state, native, text, room, length, TRUE);
}

static int count_records(handle *self)
{
	int count = 0;
	if (!self->driver || !self->real)
		return self->said;
	if (is_old_driver(self)) {
		const record *one;
		ask_all_old(self);
		for (one = self->records; one; one = one->next)
			++count;
	} else {
		SQLINTEGER number = 0;
		SQLRETURN result = SQL_ERROR;
		if (HAS_WIDE(self->driver, SQLGetDiagField))
			result = CALL_WIDE(self->driver, SQLGetDiagField)(self->kind, self->real, 0, SQL_DIAG_NUMBER, &number, SQL_IS_INTEGER, NULL);
		else if (HAS(self->driver, SQLGetDiagField))
			result = CALL(self->driver, SQLGetDiagField)(self->kind, self->real, 0, SQL_DIAG_NUMBER, &number, SQL_IS_INTEGER, NULL);
		if (SQL_SUCCEEDED(result))
			count = number;
	}
	return self->said + count;
}

static BOOL is_text_field(SQLSMALLINT field)
{
	switch (field) {
	case SQL_DIAG_SQLSTATE: case SQL_DIAG_MESSAGE_TEXT: case SQL_DIAG_CLASS_ORIGIN: case SQL_DIAG_SUBCLASS_ORIGIN: case SQL_DIAG_CONNECTION_NAME:
	case SQL_DIAG_SERVER_NAME: case SQL_DIAG_DYNAMIC_FUNCTION:
		return TRUE;
	}
	return FALSE;
}

/* The lengths of fields count bytes in both widths. */
static SQLRETURN get_field(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT number, SQLSMALLINT field, void *out, SQLSMALLINT room, SQLSMALLINT *length, BOOL wide)
{
	const int unit = wide ? sizeof(WCHAR) : 1;
	handle *const self = look_at(kind, given);
	const WCHAR *text = L"";
	BOOL whole;
	int size;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (field == SQL_DIAG_RETURNCODE) {
		*(SQLRETURN *)out = self->last;
		return SQL_SUCCESS;
	}
	if (field == SQL_DIAG_NUMBER) {
		*(SQLINTEGER *)out = count_records(self);
		return SQL_SUCCESS;
	}
	if (field == SQL_DIAG_CURSOR_ROW_COUNT || field == SQL_DIAG_ROW_COUNT || field == SQL_DIAG_DYNAMIC_FUNCTION || field == SQL_DIAG_DYNAMIC_FUNCTION_CODE)
		number = 0;
	else if (number <= 0)
		return SQL_ERROR;
	if ((!number || number > self->said) && self->driver && self->real && !is_old_driver(self)) {
		const BOOL driver_wide = HAS_WIDE(self->driver, SQLGetDiagField);
		const BOOL is_text = is_text_field(field);
		SQLSMALLINT written = 0;
		SQLRETURN result;
		awaited back = {out, room, NULL};
		if (number)
			number = (SQLSMALLINT)(number - self->said);
		if (!driver_wide && !HAS(self->driver, SQLGetDiagField))
			return SQL_ERROR;
		if (is_text && (room < 0 || !await_text(&back, out, room / unit, wide, driver_wide)))
			return SQL_ERROR;
		if (is_text)
			back.room *= driver_wide ? sizeof(WCHAR) : 1;
		if (driver_wide)
			result = CALL_WIDE(self->driver, SQLGetDiagField)(self->kind, self->real, number, field, back.at, (SQLSMALLINT)back.room, &written);
		else
			result = CALL(self->driver, SQLGetDiagField)(self->kind, self->real, number, field, back.at, (SQLSMALLINT)back.room, &written);
		if (!is_text || !SQL_SUCCEEDED(result)) {
			free_memory(back.made);
			if (length)
				*length = written;
			return result;
		}
		size = give_text(&back, out, room / unit, driver_wide ? written / (int)sizeof(WCHAR) : written, wide, &whole);
		if (length)
			*length = (SQLSMALLINT)(size * unit);
		return whole ? result : SQL_SUCCESS_WITH_INFO;
	}
	if (!number)
		return SQL_ERROR;
	if (is_text_field(field) || field == SQL_DIAG_NATIVE) {
		WCHAR state[6], message[SQL_MAX_MESSAGE_LENGTH];
		SQLINTEGER native;
		const SQLRETURN result = tell(self, number, state, &native, message, ARRAYSIZE(message), NULL, TRUE);
		if (!SQL_SUCCEEDED(result))
			return result;
		if (field == SQL_DIAG_NATIVE) {
			*(SQLINTEGER *)out = native;
			return SQL_SUCCESS;
		}
		if (field == SQL_DIAG_SQLSTATE)
			text = state;
		else if (field == SQL_DIAG_MESSAGE_TEXT)
			text = message;
		else if (field == SQL_DIAG_CLASS_ORIGIN)
			text = state[0] == 'I' && state[1] == 'M' ? L"ODBC 3.0" : L"ISO 9075";
		else if (field == SQL_DIAG_SUBCLASS_ORIGIN)
			text = (state[0] == 'I' && state[1] == 'M') || (state[0] == 'H' && state[1] == 'Y') || state[2] == 'S' ? L"ODBC 3.0" : L"ISO 9075";
		size = put_text(text, out, room / unit, wide, &whole);
		if (length)
			*length = (SQLSMALLINT)(size * unit);
		return whole ? SQL_SUCCESS : SQL_SUCCESS_WITH_INFO;
	}
	if (number > count_records(self))
		return SQL_NO_DATA;
	if (field == SQL_DIAG_ROW_NUMBER)
		*(SQLLEN *)out = SQL_NO_ROW_NUMBER;
	else if (field == SQL_DIAG_COLUMN_NUMBER)
		*(SQLINTEGER *)out = SQL_NO_COLUMN_NUMBER;
	else
		return SQL_ERROR;
	return SQL_SUCCESS;
}

SQLRETURN SQL_API SQLGetDiagField(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT number, SQLSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length)
{
	return get_field(kind, given, number, field, out, room, length, FALSE);
}

SQLRETURN SQL_API SQLGetDiagFieldW(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT number, SQLSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length)
{
	return get_field(kind, given, number, field, out, room, length, TRUE);
}
