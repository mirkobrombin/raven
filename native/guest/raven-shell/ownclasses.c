/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#define _WIN32_WINNT 0x0a00
#include "object.h"
#include "ownclasses.h"

#include <comcat.h>
#include <exdisp.h>
#include <shldisp.h>

/* Monikers and the default handlers are told by the parts that make them. */
BOOL raven_moniker_class(REFCLSID clsid);
HRESULT raven_make_moniker(REFCLSID clsid, REFIID iid, void **out);
BOOL raven_handler_class(REFCLSID clsid);

static HRESULT make_desktop(REFIID iid, void **out)
{
	return raven_folder(L"", iid, out);
}

/* The shell's objects for scripts are a component of their own, which few programs need. */
static HRESULT make_automation(REFCLSID clsid, REFIID iid, void **out)
{
	HRESULT (WINAPI *serve)(REFCLSID, REFIID, void **) = (void *)GetProcAddress(LoadLibraryW(L"raven-shelldisp.dll"), "DllGetClassObject");
	IClassFactory *factory;
	HRESULT status = serve ? serve(clsid, &IID_IClassFactory, (void **)&factory) : CLASS_E_CLASSNOTAVAILABLE;
	*out = NULL;
	if (SUCCEEDED(status)) {
		status = IClassFactory_CreateInstance(factory, NULL, iid, out);
		IClassFactory_Release(factory);
	}
	return status;
}

static HRESULT make_free_marshaler(REFIID iid, void **out)
{
	IUnknown *marshaler;
	HRESULT status = CoCreateFreeThreadedMarshaler(NULL, &marshaler);
	*out = NULL;
	if (SUCCEEDED(status)) {
		status = IUnknown_QueryInterface(marshaler, iid, out);
		IUnknown_Release(marshaler);
	}
	return status;
}

static HRESULT make_application(REFIID iid, void **out)
{
	return make_automation(&CLSID_Shell, iid, out);
}

static HRESULT make_explorer_windows(REFIID iid, void **out)
{
	return make_automation(&CLSID_ShellWindows, iid, out);
}

static const CLSID global_options_class = {0x0000034b, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const CLSID global_interface_table_class = {0x00000323, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static const CLSID free_marshaler_class = {0x0000033a, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static const struct {
	const CLSID *clsid;
	HRESULT (*make)(REFIID iid, void **out);
} own_classes[] = {
	{&CLSID_FileOpenDialog, raven_make_open_dialog}, {&CLSID_FileSaveDialog, raven_make_save_dialog}, {&CLSID_ShellLink, raven_make_shell_link},
	{&CLSID_TaskbarList, raven_make_taskbar_list}, {&CLSID_KnownFolderManager, raven_make_known_folder_manager},
	{&global_options_class, raven_make_global_options}, {&global_interface_table_class, raven_make_global_interface_table},
	{&free_marshaler_class, make_free_marshaler},
	{&CLSID_ShellDesktop, make_desktop}, {&CLSID_FileOperation, raven_make_file_operation},
	{&CLSID_EnumerableObjectCollection, raven_make_collection}, {&CLSID_DestinationList, raven_make_destination_list},
	{&CLSID_ApplicationDestinations, raven_make_destinations}, {&CLSID_ApplicationDocumentLists, raven_make_document_lists},
	{&CLSID_ProgressDialog, raven_make_progress_dialog}, {&CLSID_ApplicationAssociationRegistration, raven_make_default_programs},
	{&CLSID_ApplicationAssociationRegistrationUI, raven_make_default_programs_window}, {&CLSID_StdComponentCategoriesMgr, raven_make_category_manager},
	{&CLSID_DragDropHelper, raven_make_drag_helper}, {&CLSID_VirtualDesktopManager, raven_make_virtual_desktops},
	{&CLSID_DesktopWallpaper, raven_make_wallpaper}, {&CLSID_OpenControlPanel, raven_make_open_control_panel},
	{&CLSID_UserNotification, raven_make_notification}, {&CLSID_Shell, make_application}, {&CLSID_ShellWindows, make_explorer_windows},
};

BOOL raven_own_class(REFCLSID clsid)
{
	for (UINT at = 0; at < ARRAYSIZE(own_classes); ++at)
		if (IsEqualCLSID(clsid, own_classes[at].clsid))
			return TRUE;
	return raven_moniker_class(clsid) || raven_handler_class(clsid);
}

HRESULT raven_make_own(REFCLSID clsid, REFIID iid, void **out)
{
	for (UINT at = 0; at < ARRAYSIZE(own_classes); ++at)
		if (IsEqualCLSID(clsid, own_classes[at].clsid))
			return own_classes[at].make(iid, out);
	if (raven_moniker_class(clsid))
		return raven_make_moniker(clsid, iid, out);
	if (raven_handler_class(clsid))
		return OleCreateDefaultHandler(clsid, NULL, iid, out);
	return CLASS_E_CLASSNOTAVAILABLE;
}

/* ---- class objects ---- */

typedef struct {
	Object object;
	Face face;
	CLSID clsid;
} Factory;

static HRESULT STDMETHODCALLTYPE factory_create(IClassFactory *face, IUnknown *outer, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : raven_make_own(&OBJECT_OF(Factory, face)->clsid, iid, out);
}

static HRESULT STDMETHODCALLTYPE factory_lock(IClassFactory *face, WINBOOL lock) { return S_OK; }

static const IClassFactoryVtbl factory_methods = {UNKNOWN_METHODS, factory_create, factory_lock};
static const FaceEntry factory_faces[] = {FACE(Factory, face, IID_IClassFactory, factory_methods), NO_FACE};

HRESULT raven_own_class_object(REFCLSID clsid, REFIID iid, void **out)
{
	Factory *const self = raven_new_object(sizeof *self, factory_faces, NULL);
	if (self)
		self->clsid = *clsid;
	return raven_hand_out(self, iid, out);
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return raven_own_class(clsid) ? raven_own_class_object(clsid, iid, out) : CLASS_E_CLASSNOTAVAILABLE;
}
