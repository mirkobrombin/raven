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
