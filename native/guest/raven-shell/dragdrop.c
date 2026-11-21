/* SPDX-License-Identifier: MIT
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: OLE drag and drop inside a process.
 *
 * A window takes drops once RegisterDragDrop gave it an IDropTarget, which the window keeps as a property. DoDragDrop runs the
 * drag as Windows documents it: the mouse is captured, and on each input the source is asked whether the drag goes on
 * (QueryContinueDrag), the window under the pointer that takes drops, or the nearest parent that does, hears DragEnter, DragOver or
 * DragLeave and answers the effect it would take, the source shows that effect (GiveFeedback), and when the source says to drop,
 * the target under the pointer receives Drop. Escape cancels; messages other than input keep being dispatched meanwhile, so the
 * program goes on painting. */
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ole2.h>
#include <string.h>

static const WCHAR drop_target_property[] = L"RavenOleDropTarget";

HRESULT WINAPI RegisterDragDrop(HWND window, IDropTarget *target)
{
	if (!target)
		return E_INVALIDARG;
	if (!window || !IsWindow(window))
		return DRAGDROP_E_INVALIDHWND;
	if (GetPropW(window, drop_target_property))
		return DRAGDROP_E_ALREADYREGISTERED;
	IDropTarget_AddRef(target);
	if (!SetPropW(window, drop_target_property, (HANDLE)target)) {
		IDropTarget_Release(target);
		return E_OUTOFMEMORY;
	}
	return S_OK;
}

HRESULT WINAPI RevokeDragDrop(HWND window)
{
	IDropTarget *target;
	if (!window || !IsWindow(window))
		return DRAGDROP_E_INVALIDHWND;
	target = (IDropTarget *)RemovePropW(window, drop_target_property);
	if (!target)
		return DRAGDROP_E_NOTREGISTERED;
	IDropTarget_Release(target);
	return S_OK;
}

/* The buttons and modifier keys held now, as MK_ flags. */
static DWORD key_state(void)
{
	DWORD keys = 0;
	if (GetAsyncKeyState(VK_LBUTTON) & 0x8000)
		keys |= MK_LBUTTON;
	if (GetAsyncKeyState(VK_RBUTTON) & 0x8000)
		keys |= MK_RBUTTON;
	if (GetAsyncKeyState(VK_MBUTTON) & 0x8000)
		keys |= MK_MBUTTON;
	if (GetKeyState(VK_SHIFT) & 0x8000)
		keys |= MK_SHIFT;
	if (GetKeyState(VK_CONTROL) & 0x8000)
		keys |= MK_CONTROL;
	if (GetKeyState(VK_MENU) & 0x8000)
		keys |= MK_ALT;
	return keys;
}

/* The drop target of the window under the point, or of the nearest window containing it that has one. */
static IDropTarget *target_at(POINT point)
{
	HWND window = WindowFromPoint(point);
	while (window) {
		IDropTarget *target = (IDropTarget *)GetPropW(window, drop_target_property);
		if (target)
			return target;
		if (!(GetWindowLongW(window, GWL_STYLE) & WS_CHILD))
			break;
		window = GetParent(window);
	}
	return NULL;
}

