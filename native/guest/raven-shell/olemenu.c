/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the menu bar a container shares with the object that is active in it, and the accelerators the two share.
 *
 * The bar holds six groups of popups, by turns the container's and the object's. What the user does in one of the object's popups goes to
 * the object's window instead of the frame's. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

typedef struct {
	HMENU bar;
	LONG widths[6];
} menu_descriptor;

typedef struct shared_menu {
	struct shared_menu *next;
	HWND frame, object;
	menu_descriptor descriptor;
	HHOOK sent, posted;
	BOOL objects_popup; /* the popup open now, or the last one, is the object's */
} shared_menu;

static shared_menu *shared;
static SRWLOCK shared_lock = SRWLOCK_INIT;

HOLEMENU WINAPI OleCreateMenuDescriptor(HMENU bar, LPOLEMENUGROUPWIDTHS widths)
{
	const HGLOBAL handle = bar && widths ? GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(menu_descriptor)) : NULL;
	menu_descriptor *descriptor = handle ? GlobalLock(handle) : NULL;
	if (!descriptor)
		return NULL;
	descriptor->bar = bar;
	CopyMemory(descriptor->widths, widths->width, sizeof descriptor->widths);
	GlobalUnlock(handle);
	return (HOLEMENU)handle;
}

HRESULT WINAPI OleDestroyMenuDescriptor(HOLEMENU descriptor)
{
	if (descriptor)
		GlobalFree((HGLOBAL)descriptor);
	return S_OK;
}

/* Whether the popup at a position of the bar belongs to the object: the second, fourth and sixth groups do. */
static BOOL is_objects(const menu_descriptor *descriptor, UINT position)
{
	UINT end = 0, group;
	for (group = 0; group < 6; ++group) {
		end += (UINT)descriptor->widths[group];
		if (position < end)
			return group & 1;
	}
	return FALSE;
}

/* The shared menu of a frame, copied out so that no lock is held while its windows hear of anything. */
static BOOL find_shared(HWND frame, shared_menu *copy)
{
	const shared_menu *entry;
	AcquireSRWLockShared(&shared_lock);
	for (entry = shared; entry && entry->frame != frame; entry = entry->next)
		;
	if (entry)
		*copy = *entry;
	ReleaseSRWLockShared(&shared_lock);
	return entry != NULL;
}

static void note_popup(HWND frame, BOOL objects_popup)
{
	shared_menu *entry;
	AcquireSRWLockExclusive(&shared_lock);
	for (entry = shared; entry; entry = entry->next)
		if (entry->frame == frame)
			entry->objects_popup = objects_popup;
	ReleaseSRWLockExclusive(&shared_lock);
}

static LRESULT CALLBACK sent_hook(int code, WPARAM current, LPARAM parameter)
{
	const CWPSTRUCT *message = (const CWPSTRUCT *)parameter;
	shared_menu menu;
	if (code < 0 || !find_shared(message->hwnd, &menu))
		return CallNextHookEx(NULL, code, current, parameter);
	switch (message->message) {
	case WM_INITMENU:
		note_popup(menu.frame, FALSE);
		SendMessageW(menu.object, message->message, message->wParam, message->lParam);
		break;
	case WM_INITMENUPOPUP: {
		/* A popup of the bar says whose the ones below it are. */
		const UINT position = LOWORD(message->lParam);
		if (!HIWORD(message->lParam) && GetSubMenu(menu.descriptor.bar, (int)position) == (HMENU)message->wParam) {
			menu.objects_popup = is_objects(&menu.descriptor, position);
			note_popup(menu.frame, menu.objects_popup);
		}
		if (menu.objects_popup)
			SendMessageW(menu.object, message->message, message->wParam, message->lParam);
		break;
	}
	case WM_MENUSELECT:
		if ((HMENU)message->lParam == menu.descriptor.bar && HIWORD(message->wParam) & MF_POPUP) {
			menu.objects_popup = is_objects(&menu.descriptor, LOWORD(message->wParam));
			note_popup(menu.frame, menu.objects_popup);
		}
		/* The end of the menu, which names none, is for both. */
		if (menu.objects_popup || HIWORD(message->wParam) == 0xffff)
			SendMessageW(menu.object, message->message, message->wParam, message->lParam);
		break;
	case WM_DRAWITEM:
	case WM_MEASUREITEM:
		if (!message->wParam && menu.objects_popup)
			SendMessageW(menu.object, message->message, message->wParam, message->lParam);
		break;
	}
	return CallNextHookEx(NULL, code, current, parameter);
}

/* A command the user chose in the object's menus is the object's alone: its number may mean something else to the container. */
static LRESULT CALLBACK posted_hook(int code, WPARAM removed, LPARAM parameter)
{
	MSG *message = (MSG *)parameter;
	shared_menu menu;
	if (code >= 0 && removed == PM_REMOVE && message->message == WM_COMMAND && !HIWORD(message->wParam) && !message->lParam && find_shared(message->hwnd, &menu) &&
		menu.objects_popup) {
		SendMessageW(menu.object, WM_COMMAND, message->wParam, 0);
		message->message = WM_NULL;
	}
	return CallNextHookEx(NULL, code, removed, parameter);
}

static void forget(HWND frame)
{
	shared_menu **link, *gone = NULL;
	AcquireSRWLockExclusive(&shared_lock);
	for (link = &shared; *link; link = &(*link)->next)
		if ((*link)->frame == frame) {
			gone = *link;
			*link = gone->next;
			break;
		}
	ReleaseSRWLockExclusive(&shared_lock);
	if (!gone)
		return;
	UnhookWindowsHookEx(gone->sent);
	UnhookWindowsHookEx(gone->posted);
	HeapFree(GetProcessHeap(), 0, gone);
}

/* A frame has one shared menu at a time; without a descriptor it has its own menu back. */
HRESULT WINAPI OleSetMenuDescriptor(HOLEMENU handle, HWND frame, HWND object, LPOLEINPLACEFRAME in_place_frame, LPOLEINPLACEACTIVEOBJECT active)
{
	if (!frame || (handle && !object))
		return E_INVALIDARG;
	forget(frame);
	if (!handle)
		return S_OK;
	const menu_descriptor *descriptor = GlobalLock((HGLOBAL)handle);
	shared_menu *entry = descriptor ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *entry) : NULL;
	if (entry) {
		const DWORD thread = GetWindowThreadProcessId(frame, NULL);
		entry->frame = frame;
		entry->object = object;
		entry->descriptor = *descriptor;
		entry->sent = SetWindowsHookExW(WH_CALLWNDPROC, sent_hook, NULL, thread);
		entry->posted = SetWindowsHookExW(WH_GETMESSAGE, posted_hook, NULL, thread);
		AcquireSRWLockExclusive(&shared_lock);
		entry->next = shared;
		shared = entry;
		ReleaseSRWLockExclusive(&shared_lock);
	}
	if (descriptor)
		GlobalUnlock((HGLOBAL)handle);
	return entry ? S_OK : descriptor ? E_OUTOFMEMORY : E_INVALIDARG;
}

/* --- Accelerators. --- */

static BOOL held(int key)
{
	return GetKeyState(key) < 0;
}

BOOL WINAPI IsAccelerator(HACCEL table, int count, LPMSG message, WORD *command)
{
	ACCEL *keys;
	int index;
	BOOL found = FALSE;
	const BOOL key = message && (message->message == WM_KEYDOWN || message->message == WM_SYSKEYDOWN);
	const BOOL character = message && (message->message == WM_CHAR || message->message == WM_SYSCHAR);
	if (!table || count <= 0 || (!key && !character))
		return FALSE;
	keys = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)count * sizeof *keys);
	if (!keys)
		return FALSE;
	count = CopyAcceleratorTableW(table, keys, count);
	for (index = 0; index < count && !found; ++index) {
		if (keys[index].key != (WORD)message->wParam || !(keys[index].fVirt & FVIRTKEY) != character)
			continue;
		/* Shift and Control are part of a virtual key and already in a character; Alt tells of both. */
		if (key)
			found = !(keys[index].fVirt & FSHIFT) == !held(VK_SHIFT) && !(keys[index].fVirt & FCONTROL) == !held(VK_CONTROL) &&
				!(keys[index].fVirt & FALT) == !held(VK_MENU);
		else
			found = !(keys[index].fVirt & FALT) == (message->message == WM_CHAR);
		if (found && command)
			*command = keys[index].cmd;
	}
	HeapFree(GetProcessHeap(), 0, keys);
	return found;
}

/* The keys of the container, offered by the object that has the focus. */
HRESULT WINAPI OleTranslateAccelerator(LPOLEINPLACEFRAME frame, LPOLEINPLACEFRAMEINFO info, LPMSG message)
{
	WORD command = 0;
	if (!frame || !info || !message)
		return E_INVALIDARG;
	if (!IsAccelerator(info->haccel, (int)info->cAccelEntries, message, &command))
		return S_FALSE;
	return IOleInPlaceFrame_TranslateAccelerator(frame, message, command);
}
