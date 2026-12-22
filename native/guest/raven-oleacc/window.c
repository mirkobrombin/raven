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

static LONG child_count(const struct window_object *object)
{
	LONG count = list_items(object);
	/* The window's one child of interest is its client; the parts of the frame are asked for by their numbers. */
	if (object->identifier == OBJID_WINDOW)
		return 1;
	if (!count)
		while (child_window(object, count))
			++count;
	return count;
}

/* CHILDID_SELF is 0, an item of a list its number from 1; -1 for a child the object does not have. */
static LONG item_of(const struct window_object *object, const VARIANT *child)
{
	if (V_VT(child) != VT_I4 && V_VT(child) != VT_EMPTY)
		return -1;
	if (V_VT(child) == VT_EMPTY || !V_I4(child))
		return 0;
	return V_I4(child) > 0 && V_I4(child) <= list_items(object) ? V_I4(child) : -1;
}

/* The text of a window in memory of the process heap. */
static WCHAR *window_text(HWND window)
{
	const int length = (int)SendMessageW(window, WM_GETTEXTLENGTH, 0, 0);
	WCHAR *text = length > 0 ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (length + 1) * sizeof(WCHAR)) : NULL;
	if (text)
		SendMessageW(window, WM_GETTEXT, length + 1, (LPARAM)text);
	return text;
}

/* A control's text without the marks of its keyboard shortcut. */
static BSTR plain_text(WCHAR *text)
{
	BSTR result;
	WCHAR *to = text;
	if (!text)
		return NULL;
	for (const WCHAR *from = text; *from; ++from) {
		if (*from == L'&' && !*++from)
			break;
		*to++ = *from;
	}
	*to = 0;
	result = SysAllocString(text);
	HeapFree(GetProcessHeap(), 0, text);
	return result;
}

/* A control that shows what the user enters is named by the text before it in the dialog. */
static HWND label_of(HWND window)
{
	HWND label = GetWindow(window, GW_HWNDPREV);
	return label && class_role(label) == ROLE_SYSTEM_STATICTEXT ? label : NULL;
}

static BOOL is_labelled(DWORD role)
{
	return role == ROLE_SYSTEM_TEXT || role == ROLE_SYSTEM_COMBOBOX || role == ROLE_SYSTEM_LIST || role == ROLE_SYSTEM_SLIDER || role == ROLE_SYSTEM_PROGRESSBAR ||
		role == ROLE_SYSTEM_OUTLINE || role == ROLE_SYSTEM_HOTKEYFIELD || role == ROLE_SYSTEM_IPADDRESS;
}

static HRESULT WINAPI accessible_QueryInterface(IAccessible *iface, REFIID riid, void **out)
{
	struct window_object *object = from_accessible(iface);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_IAccessible))
		*out = &object->accessible;
	else if (IsEqualIID(riid, &IID_IOleWindow))
		*out = &object->ole_window;
	else if (IsEqualIID(riid, &IID_IEnumVARIANT))
		*out = &object->children;
	else
		return E_NOINTERFACE;
	InterlockedIncrement(&object->refs);
	return S_OK;
}

static ULONG WINAPI accessible_AddRef(IAccessible *iface) { return (ULONG)InterlockedIncrement(&from_accessible(iface)->refs); }

static ULONG WINAPI accessible_Release(IAccessible *iface)
{
	struct window_object *object = from_accessible(iface);
	const LONG refs = InterlockedDecrement(&object->refs);
	if (!refs)
		HeapFree(GetProcessHeap(), 0, object);
	return (ULONG)refs;
}

/* Programs call the methods themselves; the names for scripts would come from a type library. */
static HRESULT WINAPI accessible_GetTypeInfoCount(IAccessible *iface, UINT *count)
{
	if (!count)
		return E_POINTER;
	*count = 0;
	return S_OK;
}

static HRESULT WINAPI accessible_GetTypeInfo(IAccessible *iface, UINT index, LCID locale, ITypeInfo **info) { return E_NOTIMPL; }

static HRESULT WINAPI accessible_GetIDsOfNames(IAccessible *iface, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *identifiers) { return DISP_E_UNKNOWNNAME; }

static HRESULT WINAPI accessible_Invoke(IAccessible *iface, DISPID member, REFIID riid, LCID locale, WORD flags, DISPPARAMS *arguments, VARIANT *result, EXCEPINFO *exception, UINT *wrong)
{
	return DISP_E_MEMBERNOTFOUND;
}

static HRESULT WINAPI accessible_get_accParent(IAccessible *iface, IDispatch **parent)
{
	const struct window_object *object = from_accessible(iface);
	HWND above;
	if (!parent)
		return E_POINTER;
	*parent = NULL;
	if (object->identifier != OBJID_WINDOW)
		return window_object(object->window, (DWORD)OBJID_WINDOW, &IID_IDispatch, (void **)parent);
	above = GetAncestor(object->window, GA_PARENT);
	return above ? window_object(above, (DWORD)OBJID_CLIENT, &IID_IDispatch, (void **)parent) : S_FALSE;
}

static HRESULT WINAPI accessible_get_accChildCount(IAccessible *iface, LONG *count)
{
	if (!count)
		return E_POINTER;
	*count = child_count(from_accessible(iface));
	return S_OK;
}

static HRESULT WINAPI accessible_get_accChild(IAccessible *iface, VARIANT child, IDispatch **out)
{
	const struct window_object *object = from_accessible(iface);
	HWND window;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (V_VT(&child) != VT_I4)
		return E_INVALIDARG;
	if (item_of(object, &child) > 0)
		return S_FALSE;
	/* The parts of a window go by the numbers of their objects, which are negative, or by their place. */
	if (object->identifier == OBJID_WINDOW && (V_I4(&child) < 0 || V_I4(&child) == 1))
		return window_object(object->window, V_I4(&child) < 0 ? (DWORD)V_I4(&child) : (DWORD)OBJID_CLIENT, &IID_IDispatch, (void **)out);
	window = V_I4(&child) > 0 ? child_window(object, V_I4(&child) - 1) : NULL;
	return window ? window_object(window, (DWORD)OBJID_WINDOW, &IID_IDispatch, (void **)out) : E_INVALIDARG;
}

static HRESULT WINAPI accessible_get_accName(IAccessible *iface, VARIANT child, BSTR *name)
{
	const struct window_object *object = from_accessible(iface);
	const LONG item = item_of(object, &child);
	HWND from = object->window;
	if (!name)
		return E_POINTER;
	*name = NULL;
	if (item < 0)
		return E_INVALIDARG;
	if (item) {
		const LRESULT length = SendMessageW(object->window, LB_GETTEXTLEN, item - 1, 0);
		*name = length >= 0 ? SysAllocStringLen(NULL, (UINT)length) : NULL;
		if (*name)
			SendMessageW(object->window, LB_GETTEXT, item - 1, (LPARAM)*name);
	} else {
		if (is_labelled(class_role(object->window)))
			from = label_of(object->window);
		*name = from ? plain_text(window_text(from)) : NULL;
	}
	return *name ? S_OK : S_FALSE;
}

static HRESULT WINAPI accessible_get_accValue(IAccessible *iface, VARIANT child, BSTR *value)
{
	const struct window_object *object = from_accessible(iface);
	const LONG item = item_of(object, &child);
	WCHAR number[16], *text;
	if (!value)
		return E_POINTER;
	*value = NULL;
	if (item)
		return item < 0 ? E_INVALIDARG : S_FALSE;
	switch (object_role(object)) {
	case ROLE_SYSTEM_TEXT:
		/* A password is not told. */
		if (GetWindowLongW(object->window, GWL_STYLE) & ES_PASSWORD)
			return E_ACCESSDENIED;
		/* fall through */
	case ROLE_SYSTEM_COMBOBOX:
		text = window_text(object->window);
		*value = SysAllocString(text ? text : L"");
		if (text)
			HeapFree(GetProcessHeap(), 0, text);
		break;
	case ROLE_SYSTEM_PROGRESSBAR: {
		const LONG low = (LONG)SendMessageW(object->window, PBM_GETRANGE, TRUE, 0), high = (LONG)SendMessageW(object->window, PBM_GETRANGE, FALSE, 0);
		const LONG position = (LONG)SendMessageW(object->window, PBM_GETPOS, 0, 0);
		wsprintfW(number, L"%d%%", high > low ? MulDiv(position - low, 100, high - low) : 0);
		*value = SysAllocString(number);
		break;
	}
	case ROLE_SYSTEM_SLIDER:
		wsprintfW(number, L"%d", (int)SendMessageW(object->window, TBM_GETPOS, 0, 0));
		*value = SysAllocString(number);
		break;
	default: break;
	}
	return *value ? S_OK : S_FALSE;
}

static HRESULT nothing(const struct window_object *object, const VARIANT *child, BSTR *text)
{
	if (!text)
		return E_POINTER;
	*text = NULL;
	return item_of(object, child) < 0 ? E_INVALIDARG : S_FALSE;
}

static HRESULT WINAPI accessible_get_accDescription(IAccessible *iface, VARIANT child, BSTR *text) { return nothing(from_accessible(iface), &child, text); }

static HRESULT WINAPI accessible_get_accHelp(IAccessible *iface, VARIANT child, BSTR *text) { return nothing(from_accessible(iface), &child, text); }

static HRESULT WINAPI accessible_get_accHelpTopic(IAccessible *iface, BSTR *file, VARIANT child, LONG *topic)
{
	if (topic)
		*topic = 0;
	return nothing(from_accessible(iface), &child, file);
}

static HRESULT WINAPI accessible_get_accRole(IAccessible *iface, VARIANT child, VARIANT *role)
{
	const struct window_object *object = from_accessible(iface);
	const LONG item = item_of(object, &child);
	if (!role)
		return E_POINTER;
	V_VT(role) = VT_EMPTY;
	if (item < 0)
		return E_INVALIDARG;
	V_VT(role) = VT_I4;
	V_I4(role) = item ? ROLE_SYSTEM_LISTITEM : object_role(object);
	return S_OK;
}

static HRESULT WINAPI accessible_get_accState(IAccessible *iface, VARIANT child, VARIANT *state)
{
	const struct window_object *object = from_accessible(iface);
	const LONG item = item_of(object, &child);
	const DWORD style = (DWORD)GetWindowLongW(object->window, GWL_STYLE);
	const DWORD role = object_role(object);
	DWORD bits = 0;
	if (!state)
		return E_POINTER;
	V_VT(state) = VT_EMPTY;
	if (item < 0)
		return E_INVALIDARG;
	if (style & WS_DISABLED)
		bits |= STATE_SYSTEM_UNAVAILABLE;
	else if (object->identifier == OBJID_CLIENT && role != ROLE_SYSTEM_STATICTEXT && role != ROLE_SYSTEM_GROUPING && role != ROLE_SYSTEM_GRAPHIC)
		bits |= STATE_SYSTEM_FOCUSABLE;
	if (!IsWindowVisible(object->window))
		bits |= STATE_SYSTEM_INVISIBLE;
	if (item) {
		bits |= STATE_SYSTEM_SELECTABLE;
		if (SendMessageW(object->window, LB_GETSEL, item - 1, 0) > 0)
			bits |= STATE_SYSTEM_SELECTED;
	} else if (object->identifier == OBJID_WINDOW) {
		bits |= (style & WS_THICKFRAME ? STATE_SYSTEM_SIZEABLE : 0) | ((style & WS_CAPTION) == WS_CAPTION ? STATE_SYSTEM_MOVEABLE : 0);
	} else if (object->identifier == OBJID_CLIENT) {
		GUITHREADINFO thread = {sizeof thread};
		if (GetGUIThreadInfo(GetWindowThreadProcessId(object->window, NULL), &thread) && thread.hwndFocus == object->window)
			bits |= STATE_SYSTEM_FOCUSED;
		if (role == ROLE_SYSTEM_CHECKBUTTON || role == ROLE_SYSTEM_RADIOBUTTON || role == ROLE_SYSTEM_PUSHBUTTON) {
			const LRESULT button = SendMessageW(object->window, BM_GETSTATE, 0, 0);
			bits |= ((button & 3) == BST_CHECKED ? STATE_SYSTEM_CHECKED : 0) | ((button & 3) == BST_INDETERMINATE ? STATE_SYSTEM_MIXED : 0) | (button & BST_PUSHED ? STATE_SYSTEM_PRESSED : 0);
			if (role == ROLE_SYSTEM_PUSHBUTTON && (style & BS_TYPEMASK) == BS_DEFPUSHBUTTON)
				bits |= STATE_SYSTEM_DEFAULT;
		} else if (role == ROLE_SYSTEM_TEXT) {
			bits |= (style & ES_READONLY ? STATE_SYSTEM_READONLY : 0) | (style & ES_PASSWORD ? STATE_SYSTEM_PROTECTED : 0);
		} else if (role == ROLE_SYSTEM_STATICTEXT || role == ROLE_SYSTEM_PROGRESSBAR) {
			bits |= STATE_SYSTEM_READONLY;
		}
	}
	V_VT(state) = VT_I4;
	V_I4(state) = (LONG)bits;
	return S_OK;
}

static HRESULT WINAPI accessible_get_accKeyboardShortcut(IAccessible *iface, VARIANT child, BSTR *shortcut)
{
	const struct window_object *object = from_accessible(iface);
	HWND from = object->window;
	WCHAR keys[] = L"Alt+?", *text;
	const HRESULT known = nothing(object, &child, shortcut);
	if (known != S_FALSE || object->identifier == OBJID_WINDOW)
		return known;
	if (is_labelled(class_role(from)))
		from = label_of(from);
	text = from ? window_text(from) : NULL;
	for (const WCHAR *at = text; at && *at; ++at) {
		if (*at != L'&')
			continue;
		if (at[1] && at[1] != L'&') {
			keys[4] = at[1];
			CharLowerBuffW(keys + 4, 1);
			*shortcut = SysAllocString(keys);
			break;
		}
		if (!*++at)
			break;
	}
	if (text)
		HeapFree(GetProcessHeap(), 0, text);
	return *shortcut ? S_OK : S_FALSE;
}

static HRESULT WINAPI accessible_get_accFocus(IAccessible *iface, VARIANT *child)
{
	const struct window_object *object = from_accessible(iface);
	GUITHREADINFO thread = {sizeof thread};
	if (!child)
		return E_POINTER;
	V_VT(child) = VT_EMPTY;
	if (!GetGUIThreadInfo(GetWindowThreadProcessId(object->window, NULL), &thread) || !thread.hwndFocus)
		return S_FALSE;
	if (thread.hwndFocus == object->window) {
		V_VT(child) = VT_I4;
		V_I4(child) = CHILDID_SELF;
		return S_OK;
	}
	if (!IsChild(object->window, thread.hwndFocus))
		return S_FALSE;
	V_VT(child) = VT_DISPATCH;
	return window_object(thread.hwndFocus, (DWORD)OBJID_CLIENT, &IID_IDispatch, (void **)&V_DISPATCH(child));
}

static HRESULT WINAPI accessible_get_accSelection(IAccessible *iface, VARIANT *children)
{
	const struct window_object *object = from_accessible(iface);
	LRESULT selected;
	if (!children)
		return E_POINTER;
	V_VT(children) = VT_EMPTY;
	if (!list_items(object) || (selected = SendMessageW(object->window, LB_GETCURSEL, 0, 0)) < 0)
		return S_FALSE;
	V_VT(children) = VT_I4;
	V_I4(children) = (LONG)selected + 1;
	return S_OK;
}

static BOOL is_button(DWORD role)
{
	return role == ROLE_SYSTEM_PUSHBUTTON || role == ROLE_SYSTEM_CHECKBUTTON || role == ROLE_SYSTEM_RADIOBUTTON;
}

static HRESULT WINAPI accessible_get_accDefaultAction(IAccessible *iface, VARIANT child, BSTR *action)
{
	const struct window_object *object = from_accessible(iface);
	const HRESULT known = nothing(object, &child, action);
	const DWORD role = object_role(object);
	if (known != S_FALSE)
		return known;
	if (item_of(object, &child))
		*action = SysAllocString(L"Double Click");
	else if (role == ROLE_SYSTEM_PUSHBUTTON)
		*action = SysAllocString(L"Press");
	else if (is_button(role))
		*action = SysAllocString(role == ROLE_SYSTEM_CHECKBUTTON && SendMessageW(object->window, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"Uncheck" : L"Check");
	return *action ? S_OK : S_FALSE;
}

static HRESULT WINAPI accessible_accDoDefaultAction(IAccessible *iface, VARIANT child)
{
	const struct window_object *object = from_accessible(iface);
	const LONG item = item_of(object, &child);
	if (item < 0)
		return E_INVALIDARG;
	if (item || !is_button(object_role(object)))
		return DISP_E_MEMBERNOTFOUND;
	PostMessageW(object->window, BM_CLICK, 0, 0);
	return S_OK;
}

static HRESULT WINAPI accessible_accSelect(IAccessible *iface, LONG flags, VARIANT child)
{
	const struct window_object *object = from_accessible(iface);
	const LONG item = item_of(object, &child);
	if (item < 0 || !flags)
		return E_INVALIDARG;
	if (item && flags & SELFLAG_TAKESELECTION && SendMessageW(object->window, LB_SETCURSEL, item - 1, 0) < 0)
		return S_FALSE;
	if (flags & SELFLAG_TAKEFOCUS)
		SetFocus(object->window);
	return item || flags == SELFLAG_TAKEFOCUS ? S_OK : S_FALSE;
}

static HRESULT WINAPI accessible_accLocation(IAccessible *iface, LONG *left, LONG *top, LONG *width, LONG *height, VARIANT child)
{
	const struct window_object *object = from_accessible(iface);
	const LONG item = item_of(object, &child);
	RECT area = {0};
	if (!left || !top || !width || !height)
		return E_POINTER;
	*left = *top = *width = *height = 0;
	if (item < 0)
		return E_INVALIDARG;
	if (object->identifier == OBJID_WINDOW) {
		GetWindowRect(object->window, &area);
	} else if (item || object->identifier == OBJID_CLIENT) {
		if (item)
			SendMessageW(object->window, LB_GETITEMRECT, item - 1, (LPARAM)&area);
		else
			GetClientRect(object->window, &area);
		MapWindowPoints(object->window, NULL, (POINT *)&area, 2);
	} else {
		TITLEBARINFO title = {sizeof title};
		SCROLLBARINFO bar = {sizeof bar};
		MENUBARINFO menu = {sizeof menu};
		if (object->identifier == OBJID_TITLEBAR && GetTitleBarInfo(object->window, &title))
			area = title.rcTitleBar;
		else if ((object->identifier == OBJID_VSCROLL || object->identifier == OBJID_HSCROLL) && GetScrollBarInfo(object->window, object->identifier, &bar))
			area = bar.rcScrollBar;
		else if ((object->identifier == OBJID_MENU || object->identifier == OBJID_SYSMENU) && GetMenuBarInfo(object->window, object->identifier, 0, &menu))
			area = menu.rcBar;
		else
			return S_FALSE;
	}
	*left = area.left;
	*top = area.top;
	*width = area.right - area.left;
	*height = area.bottom - area.top;
	return S_OK;
}

static HRESULT WINAPI accessible_accNavigate(IAccessible *iface, LONG direction, VARIANT start, VARIANT *end)
{
	const struct window_object *object = from_accessible(iface);
	const LONG item = item_of(object, &start), items = list_items(object);
	HWND window = NULL;
	if (!end)
		return E_POINTER;
	V_VT(end) = VT_EMPTY;
	if (item < 0)
		return E_INVALIDARG;
	if (items && (item || direction == NAVDIR_FIRSTCHILD || direction == NAVDIR_LASTCHILD)) {
		const LONG to = direction == NAVDIR_FIRSTCHILD ? 1 : direction == NAVDIR_LASTCHILD ? items : direction == NAVDIR_NEXT || direction == NAVDIR_DOWN ? item + 1 :
			direction == NAVDIR_PREVIOUS || direction == NAVDIR_UP ? item - 1 : 0;
		if (to < 1 || to > items)
			return S_FALSE;
		V_VT(end) = VT_I4;
		V_I4(end) = to;
		return S_OK;
	}
	if (object->identifier == OBJID_WINDOW && (direction == NAVDIR_FIRSTCHILD || direction == NAVDIR_LASTCHILD)) {
		V_VT(end) = VT_DISPATCH;
		return window_object(object->window, (DWORD)OBJID_CLIENT, &IID_IDispatch, (void **)&V_DISPATCH(end));
	}
	if (direction == NAVDIR_FIRSTCHILD || direction == NAVDIR_LASTCHILD) {
		const LONG count = object->identifier == OBJID_CLIENT ? child_count(object) : 0;
		window = count ? child_window(object, direction == NAVDIR_FIRSTCHILD ? 0 : count - 1) : NULL;
	} else if (object->identifier == OBJID_WINDOW && (direction == NAVDIR_NEXT || direction == NAVDIR_PREVIOUS)) {
		window = GetWindow(object->window, direction == NAVDIR_NEXT ? GW_HWNDNEXT : GW_HWNDPREV);
	}
	if (!window)
		return S_FALSE;
	V_VT(end) = VT_DISPATCH;
	return window_object(window, (DWORD)OBJID_WINDOW, &IID_IDispatch, (void **)&V_DISPATCH(end));
}

static HRESULT WINAPI accessible_accHitTest(IAccessible *iface, LONG left, LONG top, VARIANT *child)
{
	const struct window_object *object = from_accessible(iface);
	const LONG items = list_items(object);
	POINT point = {left, top};
	RECT area;
	HWND window;
	if (!child)
		return E_POINTER;
	V_VT(child) = VT_EMPTY;
	GetWindowRect(object->window, &area);
	if (!PtInRect(&area, point))
		return S_FALSE;
	ScreenToClient(object->window, &point);
	GetClientRect(object->window, &area);
	if (object->identifier == OBJID_WINDOW && PtInRect(&area, point)) {
		V_VT(child) = VT_DISPATCH;
		return window_object(object->window, (DWORD)OBJID_CLIENT, &IID_IDispatch, (void **)&V_DISPATCH(child));
	}
	V_VT(child) = VT_I4;
	V_I4(child) = CHILDID_SELF;
	if (object->identifier != OBJID_CLIENT)
		return S_OK;
	for (LONG item = 1; item <= items; ++item)
		if (SendMessageW(object->window, LB_GETITEMRECT, item - 1, (LPARAM)&area) != LB_ERR && PtInRect(&area, point)) {
			V_I4(child) = item;
			return S_OK;
		}
	window = ChildWindowFromPointEx(object->window, point, CWP_SKIPINVISIBLE);
	if (!window || window == object->window)
		return S_OK;
	V_VT(child) = VT_DISPATCH;
	return window_object(window, (DWORD)OBJID_WINDOW, &IID_IDispatch, (void **)&V_DISPATCH(child));
}

static HRESULT WINAPI accessible_put_accName(IAccessible *iface, VARIANT child, BSTR name) { return DISP_E_MEMBERNOTFOUND; }

static HRESULT WINAPI accessible_put_accValue(IAccessible *iface, VARIANT child, BSTR value)
{
	const struct window_object *object = from_accessible(iface);
	if (item_of(object, &child))
		return E_INVALIDARG;
	if (object->identifier != OBJID_CLIENT || object_role(object) != ROLE_SYSTEM_TEXT)
		return DISP_E_MEMBERNOTFOUND;
	return SendMessageW(object->window, WM_SETTEXT, 0, (LPARAM)(value ? value : L"")) ? S_OK : S_FALSE;
}

static IAccessibleVtbl accessible_table = {accessible_QueryInterface, accessible_AddRef, accessible_Release, accessible_GetTypeInfoCount, accessible_GetTypeInfo, accessible_GetIDsOfNames,
	accessible_Invoke, accessible_get_accParent, accessible_get_accChildCount, accessible_get_accChild, accessible_get_accName, accessible_get_accValue,
	accessible_get_accDescription, accessible_get_accRole, accessible_get_accState, accessible_get_accHelp, accessible_get_accHelpTopic, accessible_get_accKeyboardShortcut,
	accessible_get_accFocus, accessible_get_accSelection, accessible_get_accDefaultAction, accessible_accSelect, accessible_accLocation, accessible_accNavigate,
	accessible_accHitTest, accessible_accDoDefaultAction, accessible_put_accName, accessible_put_accValue};

static HRESULT WINAPI ole_window_QueryInterface(IOleWindow *iface, REFIID riid, void **out) { return accessible_QueryInterface(&from_ole_window(iface)->accessible, riid, out); }

static ULONG WINAPI ole_window_AddRef(IOleWindow *iface) { return accessible_AddRef(&from_ole_window(iface)->accessible); }

static ULONG WINAPI ole_window_Release(IOleWindow *iface) { return accessible_Release(&from_ole_window(iface)->accessible); }

static HRESULT WINAPI ole_window_GetWindow(IOleWindow *iface, HWND *window)
{
	if (!window)
		return E_POINTER;
	*window = from_ole_window(iface)->window;
	return S_OK;
}

static HRESULT WINAPI ole_window_ContextSensitiveHelp(IOleWindow *iface, BOOL enter) { return E_NOTIMPL; }

static IOleWindowVtbl ole_window_table = {ole_window_QueryInterface, ole_window_AddRef, ole_window_Release, ole_window_GetWindow, ole_window_ContextSensitiveHelp};

static HRESULT WINAPI children_QueryInterface(IEnumVARIANT *iface, REFIID riid, void **out) { return accessible_QueryInterface(&from_children(iface)->accessible, riid, out); }

static ULONG WINAPI children_AddRef(IEnumVARIANT *iface) { return accessible_AddRef(&from_children(iface)->accessible); }

static ULONG WINAPI children_Release(IEnumVARIANT *iface) { return accessible_Release(&from_children(iface)->accessible); }

static HRESULT WINAPI children_Next(IEnumVARIANT *iface, ULONG count, VARIANT *children, ULONG *fetched)
{
	struct window_object *object = from_children(iface);
	const ULONG total = (ULONG)child_count(object), items = (ULONG)list_items(object);
	ULONG got = 0;
	if (!children)
		return E_POINTER;
	for (; got < count && object->next < total; ++object->next) {
		VARIANT place;
		V_VT(&place) = VT_I4;
		V_I4(&place) = (LONG)object->next + 1;
		children[got] = place;
		if (!items) {
			V_VT(&children[got]) = VT_DISPATCH;
			if (accessible_get_accChild(&object->accessible, place, &V_DISPATCH(&children[got])) != S_OK)
				continue;
		}
		++got;
	}
	if (fetched)
		*fetched = got;
	return got == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI children_Skip(IEnumVARIANT *iface, ULONG count)
{
	struct window_object *object = from_children(iface);
	const ULONG total = (ULONG)child_count(object), left = total > object->next ? total - object->next : 0;
	object->next += count < left ? count : left;
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI children_Reset(IEnumVARIANT *iface)
{
	from_children(iface)->next = 0;
	return S_OK;
}

static HRESULT WINAPI children_Clone(IEnumVARIANT *iface, IEnumVARIANT **out)
{
	const struct window_object *object = from_children(iface);
	const HRESULT result = create_window_object(object->window, object->identifier, &IID_IEnumVARIANT, (void **)out);
	if (SUCCEEDED(result))
		from_children(*out)->next = object->next;
	return result;
}

static IEnumVARIANTVtbl children_table = {children_QueryInterface, children_AddRef, children_Release, children_Next, children_Skip, children_Reset, children_Clone};

HRESULT create_window_object(HWND window, LONG identifier, REFIID riid, void **out)
{
	struct window_object *object;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsWindow(window))
		return E_INVALIDARG;
	object = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *object);
	if (!object)
		return E_OUTOFMEMORY;
	object->accessible.lpVtbl = &accessible_table;
	object->ole_window.lpVtbl = &ole_window_table;
	object->children.lpVtbl = &children_table;
	object->refs = 1;
	object->window = window;
	object->identifier = identifier;
	result = accessible_QueryInterface(&object->accessible, riid, out);
	accessible_Release(&object->accessible);
	return result;
}
