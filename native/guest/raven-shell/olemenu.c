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
