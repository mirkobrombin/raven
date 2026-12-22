/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven accessibility component: the accessible objects of windows that make none of their own, from what the window says of itself: its
 * class, style, text and the messages the standard controls answer. */
#include "oleacc.h"
#include <commctrl.h>

struct window_object {
	IAccessible accessible;
	IOleWindow ole_window;
	IEnumVARIANT children;
	LONG refs;
	HWND window;
	LONG identifier;
	ULONG next;
};

static struct window_object *from_accessible(IAccessible *iface) { return CONTAINING_RECORD(iface, struct window_object, accessible); }
static struct window_object *from_ole_window(IOleWindow *iface) { return CONTAINING_RECORD(iface, struct window_object, ole_window); }
static struct window_object *from_children(IEnumVARIANT *iface) { return CONTAINING_RECORD(iface, struct window_object, children); }

/* What the client of a window of a known class is. */
static DWORD class_role(HWND window)
{
	static const struct {
		const WCHAR *name;
		DWORD role;
	} classes[] = {{L"Edit", ROLE_SYSTEM_TEXT}, {L"RichEdit20W", ROLE_SYSTEM_TEXT}, {L"RICHEDIT50W", ROLE_SYSTEM_TEXT}, {L"ListBox", ROLE_SYSTEM_LIST}, {L"ComboBox", ROLE_SYSTEM_COMBOBOX},
		{L"ComboLBox", ROLE_SYSTEM_LIST}, {L"ScrollBar", ROLE_SYSTEM_SCROLLBAR}, {L"SysListView32", ROLE_SYSTEM_LIST}, {L"SysTreeView32", ROLE_SYSTEM_OUTLINE},
		{L"SysTabControl32", ROLE_SYSTEM_PAGETABLIST}, {L"SysHeader32", ROLE_SYSTEM_LIST}, {L"SysLink", ROLE_SYSTEM_LINK}, {L"SysAnimate32", ROLE_SYSTEM_ANIMATION},
		{L"ToolbarWindow32", ROLE_SYSTEM_TOOLBAR}, {L"msctls_statusbar32", ROLE_SYSTEM_STATUSBAR}, {L"msctls_progress32", ROLE_SYSTEM_PROGRESSBAR},
		{L"msctls_trackbar32", ROLE_SYSTEM_SLIDER}, {L"msctls_updown32", ROLE_SYSTEM_SPINBUTTON}, {L"msctls_hotkey32", ROLE_SYSTEM_HOTKEYFIELD},
		{L"SysIPAddress32", ROLE_SYSTEM_IPADDRESS}, {L"tooltips_class32", ROLE_SYSTEM_TOOLTIP}, {L"#32768", ROLE_SYSTEM_MENUPOPUP}, {L"#32770", ROLE_SYSTEM_DIALOG}};
	const DWORD style = (DWORD)GetWindowLongW(window, GWL_STYLE);
	WCHAR name[64] = {0};
	GetClassNameW(window, name, ARRAYSIZE(name));
	if (!lstrcmpiW(name, L"Button"))
		switch (style & BS_TYPEMASK) {
		case BS_CHECKBOX:
		case BS_AUTOCHECKBOX:
		case BS_3STATE:
		case BS_AUTO3STATE: return ROLE_SYSTEM_CHECKBUTTON;
		case BS_RADIOBUTTON:
		case BS_AUTORADIOBUTTON: return ROLE_SYSTEM_RADIOBUTTON;
		case BS_GROUPBOX: return ROLE_SYSTEM_GROUPING;
		default: return ROLE_SYSTEM_PUSHBUTTON;
		}
	if (!lstrcmpiW(name, L"Static"))
		return (style & SS_TYPEMASK) == SS_ICON || (style & SS_TYPEMASK) == SS_BITMAP || (style & SS_TYPEMASK) == SS_ENHMETAFILE ? ROLE_SYSTEM_GRAPHIC : ROLE_SYSTEM_STATICTEXT;
	for (UINT index = 0; index < ARRAYSIZE(classes); ++index)
		if (!lstrcmpiW(name, classes[index].name))
			return classes[index].role;
	return ROLE_SYSTEM_CLIENT;
}

static DWORD object_role(const struct window_object *object)
{
	switch ((DWORD)object->identifier) {
	case (DWORD)OBJID_WINDOW: return ROLE_SYSTEM_WINDOW;
	case (DWORD)OBJID_SYSMENU:
	case (DWORD)OBJID_MENU: return ROLE_SYSTEM_MENUBAR;
	case (DWORD)OBJID_TITLEBAR: return ROLE_SYSTEM_TITLEBAR;
	case (DWORD)OBJID_VSCROLL:
	case (DWORD)OBJID_HSCROLL: return ROLE_SYSTEM_SCROLLBAR;
	case (DWORD)OBJID_SIZEGRIP: return ROLE_SYSTEM_GRIP;
	case (DWORD)OBJID_CARET: return ROLE_SYSTEM_CARET;
	default: return class_role(object->window);
	}
}

/* The items of a list have no windows and are numbered; the children of other clients are the windows in them. */
static LONG list_items(const struct window_object *object)
{
	WCHAR name[16] = {0};
	if (object->identifier != OBJID_CLIENT)
		return 0;
	GetClassNameW(object->window, name, ARRAYSIZE(name));
	if (lstrcmpiW(name, L"ListBox") && lstrcmpiW(name, L"ComboLBox"))
		return 0;
	return (LONG)SendMessageW(object->window, LB_GETCOUNT, 0, 0);
}

static HWND child_window(const struct window_object *object, LONG index)
{
	HWND child = object->identifier == OBJID_CLIENT ? GetWindow(object->window, GW_CHILD) : NULL;
	while (child && index-- > 0)
		child = GetWindow(child, GW_HWNDNEXT);
	return child;
}
