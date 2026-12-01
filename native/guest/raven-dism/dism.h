/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of Raven DISM share: the console and log it reports to, paths, and the cabinet reader. */
#ifndef RAVEN_DISM_H
#define RAVEN_DISM_H

#include <windows.h>

extern BOOL windows_64;

void say(const WCHAR *text);
WCHAR upper(WCHAR c);
BOOL starts_with(const WCHAR *text, const WCHAR *prefix);
BOOL same(const WCHAR *a, const WCHAR *b);
void join(WCHAR *path, const WCHAR *folder, const WCHAR *name);
BOOL unpack(const WCHAR *program, const WCHAR *folder);

/* servicing.c: dism /Online /Add-Package with a servicing package, a cabinet as Windows Update ships one. */
DWORD add_servicing_package(const WCHAR *cabinet);
DWORD add_appx_packages(const WCHAR *const *dependencies, int count, const WCHAR *package);

#endif
