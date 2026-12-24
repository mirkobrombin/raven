/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbccp32 component: what installers and the administrator write about drivers and data sources. */
#ifndef RAVEN_ODBCCP32_INSTALLER_H
#define RAVEN_ODBCCP32_INSTALLER_H

#include <windows.h>
#include <sql.h>
#include <sqlext.h>
#include <odbcinst.h>

#define SOURCES L"Software\\ODBC\\ODBC.INI"
#define DRIVERS L"Software\\ODBC\\ODBCINST.INI"

/* errors.c */
void *take_memory(SIZE_T size);
void free_memory(void *memory);
/* The texts of the ANSI functions; a list ends with an empty text. */
WCHAR *widen(const char *text);
WCHAR *widen_list(const char *list);
/* Writes a text of UTF-16 where an ANSI program wants it; FALSE when it was cut. */
BOOL narrow_into(const WCHAR *text, int size, char *out, int room, WORD *length);
void clear_errors(void);
BOOL refuse(DWORD code);

/* profile.c */
extern UWORD config_mode;
/* The hives where the present mode looks for sources, and the one where it writes. */
int source_roots(HKEY out[2]);
HKEY written_root(void);
BOOL read_text(HKEY root, const WCHAR *key, const WCHAR *section, const WCHAR *name, WCHAR *out, DWORD size);
BOOL write_text(HKEY root, const WCHAR *key, const WCHAR *section, const WCHAR *name, const WCHAR *text);
BOOL delete_section(HKEY root, const WCHAR *key, const WCHAR *section);

/* administer.c */
extern HINSTANCE this_library;
/* Lets the user choose a driver. */
BOOL choose_driver(HWND owner, WCHAR *out, int size);

#endif
