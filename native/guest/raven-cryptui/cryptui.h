/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of cryptui.dll share. */
#ifndef RAVEN_CRYPTUI_H
#define RAVEN_CRYPTUI_H

#include <windows.h>
#include <prsht.h>
#include <wincrypt.h>
#include <cryptuiapi.h>

#define EXPORT __declspec(dllexport)

/* A text that grows as it is written. */
struct text {
	WCHAR *data;
	DWORD length, room;
};

extern HINSTANCE this_module;

BOOL fail(DWORD error);
void *allocate(SIZE_T size);
void release(void *memory);
WCHAR *widen(const char *text);
void add_text(struct text *to, const WCHAR *more);
void add_date(struct text *to, const FILETIME *when);
void add_name(struct text *to, const CERT_CONTEXT *certificate, DWORD flags);

BOOL view_certificate(HWND owner, const WCHAR *title, const CERT_CONTEXT *certificate, DWORD flags);

#endif
