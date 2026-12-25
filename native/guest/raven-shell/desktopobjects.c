/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: small objects of the desktop. The pictures dragged along with the pointer and the virtual desktops are the host's
 * own; its wallpaper is what SystemParametersInfo knows, and a notification goes through the notification area. */
#define _WIN32_WINNT 0x0a00
#include "object.h"

typedef struct {
	Object object;
	Face first, second;
} Small;

/* ---- the picture of what is dragged ---- */

/* The bitmap is the helper's from here on. */
static HRESULT STDMETHODCALLTYPE source_bitmap(IDragSourceHelper2 *face, LPSHDRAGIMAGE image, IDataObject *data)
{
	if (!image || !data)
		return E_INVALIDARG;
	if (image->hbmpDragImage)
		DeleteObject(image->hbmpDragImage);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE source_window(IDragSourceHelper2 *face, HWND window, POINT *point, IDataObject *data)
{
	SHDRAGIMAGE image = {0};
	if (!data)
		return E_INVALIDARG;
	if (window && SendMessageW(window, RegisterWindowMessageW(L"ShellGetDragImage"), 0, (LPARAM)&image) && image.hbmpDragImage)
		DeleteObject(image.hbmpDragImage);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE source_flags(IDragSourceHelper2 *face, DWORD flags) { return S_OK; }

static HRESULT STDMETHODCALLTYPE target_enter(IDropTargetHelper *face, HWND window, IDataObject *data, POINT *point, DWORD effect) { return S_OK; }
static HRESULT STDMETHODCALLTYPE target_leave(IDropTargetHelper *face) { return S_OK; }
static HRESULT STDMETHODCALLTYPE target_over(IDropTargetHelper *face, POINT *point, DWORD effect) { return S_OK; }
static HRESULT STDMETHODCALLTYPE target_drop(IDropTargetHelper *face, IDataObject *data, POINT *point, DWORD effect) { return S_OK; }
static HRESULT STDMETHODCALLTYPE target_show(IDropTargetHelper *face, WINBOOL show) { return S_OK; }

static const IDragSourceHelper2Vtbl source_methods = {UNKNOWN_METHODS, source_bitmap, source_window, source_flags};
static const IDropTargetHelperVtbl target_methods = {UNKNOWN_METHODS, target_enter, target_leave, target_over, target_drop, target_show};
static const FaceEntry drag_faces[] = {FACE(Small, first, IID_IDragSourceHelper2, source_methods), FACE(Small, first, IID_IDragSourceHelper, source_methods),
	FACE(Small, second, IID_IDropTargetHelper, target_methods), NO_FACE};

HRESULT raven_make_drag_helper(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Small), drag_faces, NULL), iid, out);
}

/* ---- virtual desktops ---- */

/* The one desktop a program can see. */
static const GUID only_desktop = {0x5c1f9c6e, 0x3a0b, 0x4c57, {0x9d, 0x2e, 0x61, 0x7a, 0x44, 0x0f, 0xb8, 0x13}};

static HRESULT known_window(HWND window)
{
	return IsWindow(window) ? S_OK : HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
}

static HRESULT STDMETHODCALLTYPE desktops_current(IVirtualDesktopManager *face, HWND window, WINBOOL *current)
{
	if (!current)
		return E_POINTER;
	*current = IsWindow(window);
	return known_window(window);
}

static HRESULT STDMETHODCALLTYPE desktops_of(IVirtualDesktopManager *face, HWND window, GUID *desktop)
{
	if (!desktop)
		return E_POINTER;
	*desktop = IsWindow(window) ? only_desktop : GUID_NULL;
	return known_window(window);
}

static HRESULT STDMETHODCALLTYPE desktops_move(IVirtualDesktopManager *face, HWND window, REFGUID desktop)
{
	return IsEqualGUID(desktop, &only_desktop) ? known_window(window) : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

static const IVirtualDesktopManagerVtbl desktops_methods = {UNKNOWN_METHODS, desktops_current, desktops_of, desktops_move};
static const FaceEntry desktops_faces[] = {FACE(Small, first, IID_IVirtualDesktopManager, desktops_methods), NO_FACE};

HRESULT raven_make_virtual_desktops(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Small), desktops_faces, NULL), iid, out);
}

/* ---- the wallpaper ---- */

#define DESKTOP_KEY L"Control Panel\\Desktop"
