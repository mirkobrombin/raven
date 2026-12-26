/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the classes a library of filters makes objects of. */
#pragma once

#include "quartz.h"

/* What a class does when it is asked for a part of another object: it refuses, makes one, makes one but words the refusal of an interface as
 * that of the part, or makes an object of its own as if it was not asked. */
typedef enum { STANDS_ALONE, JOINS, JOINS_ALONE, OVERLOOKS } class_joins;

typedef struct {
	const CLSID *identity;
	HRESULT (*make)(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
	class_joins joins;
} class_entry;

/* What DllGetClassObject answers for a table of classes. */
HRESULT give_class(const class_entry *classes, ULONG count, REFCLSID identity, REFIID iid, void **out);
/* Whether objects of the library's factories are locked. */
BOOL locked(void);
