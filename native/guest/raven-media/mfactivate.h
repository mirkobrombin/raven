/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The objects that make a source, a sink or a transform later, in mfplat.dll and mf.dll. */
#pragma once

#include <mfobjects.h>

/* Makes the object of an IMFActivate from its attributes and from the object it was given to make it `with`, and shuts it down. */
typedef struct {
	HRESULT (*make)(IMFAttributes *attributes, IUnknown *with, IUnknown **out);
	void (*shut)(IUnknown *made);
} maker;

/* The attributes are copied; NULL for none. The maker must stay; `with` may be NULL. */
HRESULT make_activate(IMFAttributes *attributes, const maker *maker, IUnknown *with, IMFActivate **out);
