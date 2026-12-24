/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the classes a library of filters makes objects of. */
#pragma once

#include "quartz.h"

typedef struct {
	const CLSID *identity;
	HRESULT (*make)(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
	/* Whether the object can be a part of another one. */
	BOOL joins;
} class_entry;

/* What DllGetClassObject answers for a table of classes. */
HRESULT give_class(const class_entry *classes, ULONG count, REFCLSID identity, REFIID iid, void **out);
/* Whether objects of the library's factories are locked. */
BOOL locked(void);
