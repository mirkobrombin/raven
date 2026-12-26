/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the object that answers for a kind of file, and what the menu and the icon of a file are made with. */
#pragma once

#include "items.h"

HRESULT raven_association(REFIID iid, void **out);
/* The menu of items of a folder, and the source of the icon of a path. */
HRESULT raven_items_menu(HWND window, IShellFolder *folder, UINT count, PCUITEMID_CHILD_ARRAY items, REFIID iid, void **out);
HRESULT raven_path_icon(const WCHAR *path, REFIID iid, void **out);
/* What a program calls itself, or the name of its file. */
void raven_program_name(const WCHAR *program, WCHAR *out, int room);
