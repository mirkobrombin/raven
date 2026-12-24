/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: how a connection finds its driver, and begins and ends with it. */
#include "manager.h"
#include <odbcinst.h>

/* The environment of a driver for one of ours, made for the first connection with it. */
static service *join_service(connection *self, driver *what)
{
	environment *const home = self->home;
	service *one;
	SQLHANDLE real;
	EnterCriticalSection(&list_lock);
	for (one = home->services; one && one->driver != what; one = one->next)
		;
	if (one)
		++one->uses;
	LeaveCriticalSection(&list_lock);
	if (one)
		return one;
	if (!SQL_SUCCEEDED(allocate_real(what, SQL_HANDLE_ENV, SQL_NULL_HANDLE, &real)))
		return NULL;
	if (HAS(what, SQLSetEnvAttr))
		CALL(what, SQLSetEnvAttr)(real, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)(ULONG_PTR)home->version, 0);
	if (!(one = take_memory(sizeof *one))) {
		free_real(what, SQL_HANDLE_ENV, real);
		return NULL;
	}
	one->driver = what;
	one->real = real;
	one->uses = 1;
	EnterCriticalSection(&list_lock);
	one->next = home->services;
	home->services = one;
	LeaveCriticalSection(&list_lock);
	return one;
}

static void leave_service(connection *self)
{
	service **link, *const one = self->service;
	BOOL last;
	self->service = NULL;
	EnterCriticalSection(&list_lock);
	last = !--one->uses;
	if (last) {
		for (link = &self->home->services; *link != one; link = &(*link)->next)
			;
		*link = one->next;
	}
	LeaveCriticalSection(&list_lock);
	if (last) {
		free_real(one->driver, SQL_HANDLE_ENV, one->real);
		free_memory(one);
	}
}

/* Lets go of the driver. */
void end_line(connection *self)
{
	driver *const what = self->base.driver;
	forget_children(self);
	self->connected = self->browsing = FALSE;
	if (self->base.real)
		free_real(what, SQL_HANDLE_DBC, self->base.real);
	self->base.real = NULL;
	if (self->service)
		leave_service(self);
	self->base.driver = NULL;
	if (what)
		leave_driver(what);
}

static SQLRETURN begin_line(connection *self, const WCHAR *path)
{
	driver *const what = load_driver(path);
	if (!what)
		return fail(&self->base, NOT_LOADED);
	self->base.driver = what;
	if (!(self->service = join_service(self, what))) {
		end_line(self);
		return fail(&self->base, NO_DRIVER_ENVIRONMENT);
	}
	if (!SQL_SUCCEEDED(allocate_real(what, SQL_HANDLE_DBC, self->service->real, &self->base.real))) {
		self->base.real = NULL;
		end_line(self);
		return fail(&self->base, NO_DRIVER_CONNECTION);
	}
	apply_saved(self);
	return SQL_SUCCESS;
}

/* The driver keeps what went wrong until the program has read it, so a connection that failed stays with it until the next try. */
static SQLRETURN enter_free_line(connection *self)
{
	if (self->connected)
		return fail(&self->base, CONNECTED);
	if (self->base.driver && !self->browsing)
		end_line(self);
	return SQL_SUCCESS;
}

static SQLRETURN end_connect(connection *self, SQLRETURN result)
{
	self->connected = SQL_SUCCEEDED(result);
	self->browsing = result == SQL_NEED_DATA;
	/* An attribute that the driver refused is no reason to go without the connection, but the program hears of it. */
	if (result == SQL_SUCCESS && self->base.said)
		result = SQL_SUCCESS_WITH_INFO;
	return leave(&self->base, result);
}

static SQLRETURN connect_to(SQLHDBC given, const void *source, SQLSMALLINT source_length, const void *user, SQLSMALLINT user_length, const void *word,
	SQLSMALLINT word_length, BOOL wide)
{
	connection *const self = enter_line(given);
	WCHAR path[MAX_PATH], *name;
	passed texts[3];
	SQLRETURN result;
	BOOL driver_wide;
	int index;
	if (!self)
		return SQL_INVALID_HANDLE;
	if ((source_length < 0 && source_length != SQL_NTS) || (user_length < 0 && user_length != SQL_NTS) || (word_length < 0 && word_length != SQL_NTS))
		return fail(&self->base, BAD_LENGTH);
	if (self->browsing)
		return fail(&self->base, CONNECTED);
	if (!SQL_SUCCEEDED(result = enter_free_line(self)))
		return result;
	if (!(name = source ? widen(source, source_length, wide) : copy_wide(L"DEFAULT")))
		return fail(&self->base, NO_MEMORY);
	if (lstrlenW(name) > SQL_MAX_DSN_LENGTH) {
		free_memory(name);
		return fail(&self->base, NAME_TOO_LONG);
	}
	index = driver_of_source(name[0] ? name : L"DEFAULT", path, MAX_PATH) || driver_of_source(L"DEFAULT", path, MAX_PATH);
	free_memory(name);
	if (!index)
		return fail(&self->base, NO_SOURCE);
	if (!SQL_SUCCEEDED(result = begin_line(self, path)))
		return result;
	driver_wide = HAS_WIDE(self->base.driver, SQLConnect);
	if (!driver_wide && !HAS(self->base.driver, SQLConnect)) {
		end_line(self);
		return fail(&self->base, NO_FUNCTION);
	}
	pass_text(&texts[0], source, source_length, wide, driver_wide);
	pass_text(&texts[1], user, user_length, wide, driver_wide);
	pass_text(&texts[2], word, word_length, wide, driver_wide);
	if (driver_wide)
		result = CALL_WIDE(self->base.driver, SQLConnect)(self->base.real, texts[0].text, (SQLSMALLINT)texts[0].length, texts[1].text,
			(SQLSMALLINT)texts[1].length, texts[2].text, (SQLSMALLINT)texts[2].length);
	else
		result = CALL(self->base.driver, SQLConnect)(self->base.real, texts[0].text, (SQLSMALLINT)texts[0].length, texts[1].text,
			(SQLSMALLINT)texts[1].length, texts[2].text, (SQLSMALLINT)texts[2].length);
	for (index = 0; index < 3; ++index)
		drop_text(&texts[index]);
	return end_connect(self, result);
}

SQLRETURN SQL_API SQLConnect(SQLHDBC given, SQLCHAR *source, SQLSMALLINT source_length, SQLCHAR *user, SQLSMALLINT user_length, SQLCHAR *word,
	SQLSMALLINT word_length)
{
	return connect_to(given, source, source_length, user, user_length, word, word_length, FALSE);
}

SQLRETURN SQL_API SQLConnectW(SQLHDBC given, SQLWCHAR *source, SQLSMALLINT source_length, SQLWCHAR *user, SQLSMALLINT user_length, SQLWCHAR *word,
	SQLSMALLINT word_length)
{
	return connect_to(given, source, source_length, user, user_length, word, word_length, TRUE);
}
