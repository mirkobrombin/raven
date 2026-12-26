/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the classes it serves itself, for the calls that create objects, for class objects and for DllGetClassObject. */
#pragma once

#include <windows.h>
#include <objbase.h>

/* Whether the calling thread is in an apartment: what COM's calls answer one that is not. */
HRESULT raven_com_ready(void);

/* Whether the component serves a class, and an object of it. */
BOOL raven_own_class(REFCLSID clsid);
HRESULT raven_make_own(REFCLSID clsid, REFIID iid, void **out);
HRESULT raven_own_class_object(REFCLSID clsid, REFIID iid, void **out);

/* The objects, each by the part that makes it. */
HRESULT raven_make_open_dialog(REFIID iid, void **out);
HRESULT raven_make_save_dialog(REFIID iid, void **out);
HRESULT raven_make_taskbar_list(REFIID iid, void **out);
HRESULT raven_make_global_options(REFIID iid, void **out);
HRESULT raven_make_shell_link(REFIID iid, void **out);
HRESULT raven_make_known_folder_manager(REFIID iid, void **out);
HRESULT raven_make_global_interface_table(REFIID iid, void **out);
HRESULT raven_make_file_operation(REFIID iid, void **out);
HRESULT raven_make_collection(REFIID iid, void **out);
HRESULT raven_make_destination_list(REFIID iid, void **out);
HRESULT raven_make_destinations(REFIID iid, void **out);
HRESULT raven_make_document_lists(REFIID iid, void **out);
HRESULT raven_make_progress_dialog(REFIID iid, void **out);
HRESULT raven_make_default_programs(REFIID iid, void **out);
HRESULT raven_make_default_programs_window(REFIID iid, void **out);
HRESULT raven_make_category_manager(REFIID iid, void **out);
HRESULT raven_make_drag_helper(REFIID iid, void **out);
HRESULT raven_make_virtual_desktops(REFIID iid, void **out);
HRESULT raven_make_wallpaper(REFIID iid, void **out);
HRESULT raven_make_open_control_panel(REFIID iid, void **out);
HRESULT raven_make_notification(REFIID iid, void **out);
