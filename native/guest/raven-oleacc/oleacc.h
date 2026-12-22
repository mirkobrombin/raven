/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of the accessibility component share. */
#ifndef RAVEN_OLEACC_H
#define RAVEN_OLEACC_H

#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <oleauto.h>
#include <oleacc.h>
#include <string.h>

/* The object of a window (OBJID_WINDOW), of what is inside its frame (OBJID_CLIENT) or of a part of the frame. */
HRESULT create_window_object(HWND window, LONG identifier, REFIID riid, void **out);
/* The object that stands for a window among the children of its parent: the program's own when it answers, or the one above. */
HRESULT window_object(HWND window, DWORD identifier, REFIID riid, void **out);

#endif
