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
