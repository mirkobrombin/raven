/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: attributes of environments, connections and statements, and the options that ODBC 2 had for them. */
#include "manager.h"

static SQLUINTEGER pooling = SQL_CP_OFF;

SQLRETURN SQL_API SQLSetEnvAttr(SQLHENV given, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	const SQLUINTEGER number = (SQLUINTEGER)(ULONG_PTR)value;
	environment *const self = enter(given, SQL_HANDLE_ENV);
	(void)length;
	/* Pooling is for the whole program. Connections end when the program ends them, with it or without. */
	if (attribute == SQL_ATTR_CONNECTION_POOLING && (self || !given)) {
		if (number > SQL_CP_ONE_PER_HENV && number != 3)
			return self ? fail(&self->base, BAD_VALUE) : SQL_ERROR;
		pooling = number;
		return self ? leave(&self->base, SQL_SUCCESS) : SQL_SUCCESS;
	}
	if (!self)
		return SQL_INVALID_HANDLE;
	switch (attribute) {
	case SQL_ATTR_ODBC_VERSION:
		if (self->connections)
			return fail(&self->base, SEQUENCE);
		if (number != SQL_OV_ODBC2 && number != SQL_OV_ODBC3 && number != SQL_OV_ODBC3_80)
			return fail(&self->base, BAD_VALUE);
		self->version = number;
		break;
	case SQL_ATTR_CP_MATCH:
		if (number > SQL_CP_RELAXED_MATCH)
			return fail(&self->base, BAD_VALUE);
		self->match = number;
		break;
	case SQL_ATTR_OUTPUT_NTS:
		if (number != SQL_TRUE)
			return fail(&self->base, number ? BAD_VALUE : NOT_IMPLEMENTED);
		break;
	default:
		return fail(&self->base, BAD_OPTION);
	}
	return leave(&self->base, SQL_SUCCESS);
}

SQLRETURN SQL_API SQLGetEnvAttr(SQLHENV given, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER room, SQLINTEGER *length)
{
	environment *const self = enter(given, SQL_HANDLE_ENV);
	SQLUINTEGER number;
	(void)room;
	if (!self && (given || attribute != SQL_ATTR_CONNECTION_POOLING))
		return SQL_INVALID_HANDLE;
	switch (attribute) {
	case SQL_ATTR_CONNECTION_POOLING: number = pooling; break;
	case SQL_ATTR_ODBC_VERSION: number = self->version; break;
	case SQL_ATTR_CP_MATCH: number = self->match; break;
	case SQL_ATTR_OUTPUT_NTS: number = SQL_TRUE; break;
	default: return fail(&self->base, BAD_OPTION);
	}
	if (value)
		*(SQLUINTEGER *)value = number;
	if (length)
		*length = sizeof number;
	return self ? leave(&self->base, SQL_SUCCESS) : SQL_SUCCESS;
}

/* ---- connections ---- */

static BOOL is_text(SQLINTEGER attribute)
{
	return attribute == SQL_ATTR_CURRENT_CATALOG || attribute == SQL_ATTR_TRACEFILE || attribute == SQL_ATTR_TRANSLATE_LIB;
}
