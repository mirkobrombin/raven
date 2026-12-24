/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: the drivers that are loaded, each once. */
#include "manager.h"

static driver *drivers;

#define NAME(name, id) #name,
static const char *const names[FUNCTIONS] = {PLAIN_FUNCTIONS(NAME) TEXT_FUNCTIONS(NAME)};
#undef NAME

static void find_functions(driver *self)
{
	int index;
	for (index = 0; index < FUNCTIONS; ++index) {
		char name[40];
		self->narrow_one[index] = GetProcAddress(self->library, names[index]);
		if (index < at_SQLColAttributes)
			continue;
		lstrcpyA(name, names[index]);
		lstrcatA(name, "W");
		self->wide_one[index] = GetProcAddress(self->library, name);
		if (!self->narrow_one[index]) {
			name[lstrlenA(name) - 1] = 'A';
			self->narrow_one[index] = GetProcAddress(self->library, name);
		}
	}
	self->wide = HAS_WIDE(self, SQLConnect) || HAS_WIDE(self, SQLDriverConnect);
}

driver *load_driver(const WCHAR *path)
{
	driver *self;
	EnterCriticalSection(&list_lock);
	for (self = drivers; self; self = self->next)
		if (!lstrcmpiW(self->path, path))
			break;
	if (self) {
		++self->uses;
	} else if ((self = take_memory(sizeof *self))) {
		lstrcpynW(self->path, path, MAX_PATH);
		/* The libraries beside the driver are its own. */
		self->library = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
		if (self->library) {
			find_functions(self);
			self->uses = 1;
			self->next = drivers;
			drivers = self;
		} else {
			free_memory(self);
			self = NULL;
		}
	}
	LeaveCriticalSection(&list_lock);
	return self;
}

void leave_driver(driver *self)
{
	driver **link;
	EnterCriticalSection(&list_lock);
	if (!--self->uses) {
		for (link = &drivers; *link != self; link = &(*link)->next)
			;
		*link = self->next;
		FreeLibrary(self->library);
		free_memory(self);
	}
	LeaveCriticalSection(&list_lock);
}
