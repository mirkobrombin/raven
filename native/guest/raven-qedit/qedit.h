/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qedit component: the classes of qedit.dll. */
#pragma once

#include "../raven-quartz/classes.h"
#include <qedit.h>

DEFINE_GUID(CLSID_NullRenderer, 0xc1f400a4, 0x3f08, 0x11d3, 0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37);

HRESULT new_grabber(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
HRESULT new_sink(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
HRESULT new_detector(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
