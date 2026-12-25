/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: the control pages of help hold, a button for the pages that belong to the one shown, for a shortcut or for closing the
 * window; scripts press it with HHClick. */
#include "hhctrl.h"
#include <objsafe.h>
#include <shellapi.h>

enum { ID_CLICK = 1, ID_TEXT };

typedef struct {
	IOleObject object;
	IOleInPlaceObject place;
	IPersistPropertyBag bag;
	IDispatch names;
	IObjectSafety safety;
	LONG references;
	IOleClientSite *client;
	IOleInPlaceSite *held;
	HWND window;
	SIZEL extent;
	/* What the button does and what is written on it; the pages as "title;page" texts. */
	WCHAR *command, *text, *flags, *items[64];
} button;

#define OWN(face, part) CONTAINING_RECORD(face, button, part)

static HRESULT query(button *self, REFIID riid, void **out)
{
	*out = NULL;
	if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IOleObject))
		*out = &self->object;
	else if (IsEqualGUID(riid, &IID_IOleInPlaceObject) || IsEqualGUID(riid, &IID_IOleWindow))
		*out = &self->place;
	else if (IsEqualGUID(riid, &IID_IPersistPropertyBag) || IsEqualGUID(riid, &IID_IPersist))
		*out = &self->bag;
	else if (IsEqualGUID(riid, &IID_IDispatch))
		*out = &self->names;
	else if (IsEqualGUID(riid, &IID_IObjectSafety))
		*out = &self->safety;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static void leave_place(button *self)
{
	IOleInPlaceSite *const held = self->held;
	if (self->window) {
		SetWindowLongPtrW(self->window, GWLP_USERDATA, 0);
		DestroyWindow(self->window);
	}
	self->window = NULL;
	self->held = NULL;
	if (held) {
		IOleInPlaceSite_OnInPlaceDeactivate(held);
		IOleInPlaceSite_Release(held);
	}
}

static ULONG drop(button *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	int index;
	if (left)
		return left;
	self->references = 1;
	leave_place(self);
	if (self->client)
		IOleClientSite_Release(self->client);
	release_memory(self->command);
	release_memory(self->text);
	release_memory(self->flags);
	for (index = 0; index < ARRAYSIZE(self->items); ++index)
		release_memory(self->items[index]);
	release_memory(self);
	InterlockedDecrement(&objects);
	return 0;
}

#define UNKNOWN(type, part) \
	static HRESULT WINAPI part##_QueryInterface(type *face, REFIID riid, void **out) { return query(OWN(face, part), riid, out); } \
	static ULONG WINAPI part##_AddRef(type *face) { return InterlockedIncrement(&OWN(face, part)->references); } \
	static ULONG WINAPI part##_Release(type *face) { return drop(OWN(face, part)); }

UNKNOWN(IOleObject, object)
UNKNOWN(IOleInPlaceObject, place)
UNKNOWN(IPersistPropertyBag, bag)
UNKNOWN(IDispatch, names)
UNKNOWN(IObjectSafety, safety)

/* ---- what it does ---- */

static help_window *window_of(const button *self)
{
	HWND at = self->window;
	IOleInPlaceSite *place;
	/* A button no one sees still knows the window of its page. */
	if (!at && self->client && SUCCEEDED(IOleClientSite_QueryInterface(self->client, &IID_IOleInPlaceSite, (void **)&place))) {
		if (FAILED(IOleInPlaceSite_GetWindow(place, &at)))
			at = NULL;
		IOleInPlaceSite_Release(place);
	}
	at = at ? GetAncestor(at, GA_ROOT) : NULL;
	return at ? (help_window *)GetPropW(at, L"RavenHelp") : NULL;
}

static void show_pages(button *self, help_window *owner)
{
	WCHAR *pages = NULL, *titles = NULL;
	SIZE_T pages_size = 1, titles_size = 1;
	const WCHAR *chosen;
	int index, count = 0;
	for (index = 0; index < ARRAYSIZE(self->items); ++index)
		if (self->items[index]) {
			pages_size += lstrlenW(self->items[index]) + 2;
			titles_size += lstrlenW(self->items[index]) + 2;
		}
	pages = allocate(pages_size * sizeof *pages);
	titles = allocate(titles_size * sizeof *titles);
	if (pages && titles) {
		WCHAR *page = pages, *title = titles;
		for (index = 0; index < ARRAYSIZE(self->items); ++index) {
			const WCHAR *const item = self->items[index], *const parted = item ? StrChrW(item, ';') : NULL;
			if (!parted)
				continue;
			lstrcpynW(title, item, parted - item + 1);
			lstrcpynW(page, parted + 1, StrCSpnW(parted + 1, L";") + 1);
			title += lstrlenW(title) + 1;
			page += lstrlenW(page) + 1;
			++count;
		}
		chosen = !count ? NULL : count == 1 ? pages : choose_page(owner ? owner->handle : NULL, pages, titles);
		if (chosen && owner && owner->browser) {
			WCHAR *const whole = topic_address(owner->book, chosen);
			const BSTR address = SysAllocString(whole);
			IWebBrowser2_Navigate(owner->browser, address, NULL, NULL, NULL, NULL);
			SysFreeString(address);
			release_memory(whole);
		}
	}
	release_memory(pages);
	release_memory(titles);
}

static void press(button *self)
{
	help_window *const owner = window_of(self);
	const WCHAR *const command = self->command ? self->command : L"";
	if (!StrCmpNIW(command, L"Related Topics", 14)) {
		show_pages(self, owner);
	} else if (!StrCmpNIW(command, L"ALink", 5) || !StrCmpNIW(command, L"KLink", 5)) {
		if (owner && owner->book && self->items[0]) {
			const WCHAR *const words = StrChrW(self->items[0], ';');
			HH_AKLINK link = {sizeof link};
			link.pszKeywords = words ? words + 1 : self->items[0];
			link.pszWindow = owner->type ? owner->type->wide.pszType : NULL;
			look_up(owner->handle, open_book(owner->book->path), *command == 'A' || *command == 'a' ? L"ALink Name" : NULL, &link);
		}
	} else if (!StrCmpNIW(command, L"Close", 5)) {
		if (owner)
			PostMessageW(owner->handle, WM_CLOSE, 0, 0);
	} else if (!StrCmpNIW(command, L"Minimize", 8) || !StrCmpNIW(command, L"Maximize", 8)) {
		if (owner)
			ShowWindow(owner->handle, command[1] == 'i' ? SW_MINIMIZE : IsZoomed(owner->handle) ? SW_RESTORE : SW_MAXIMIZE);
	} else if (!StrCmpNIW(command, L"HH Version", 10)) {
		MessageBoxW(owner ? owner->handle : NULL, L"HTML Help 4.74", L"HTML Help", MB_OK);
	} else if (!StrCmpNIW(command, L"Shortcut", 8) || !StrCmpNIW(command, L"WinHelp", 7)) {
		/* "window class,program,arguments;message,word,value": a window that is there is told, and otherwise the program is started. Books come
		 * from anywhere, so the user says whether a program starts. */
		const WCHAR *const item = self->items[0], *const parts = item ? StrChrW(item, ';') : NULL;
		WCHAR *const first = item ? copy_part(item, parts ? parts - item : lstrlenW(item)) : NULL;
		WCHAR *program = first ? StrChrW(first, ',') : NULL, *arguments;
		HWND there;
		/* Only for the pages of a help window: a page of the web has no such say. */
		if (!first || !owner) {
			release_memory(first);
			return;
		}
		if (program)
			*program++ = 0;
		arguments = program ? StrChrW(program, ',') : NULL;
		if (arguments)
			*arguments++ = 0;
		there = *first ? FindWindowW(first, NULL) : NULL;
		if (!there && program && *program) {
			WCHAR question[600];
			wnsprintfW(question, ARRAYSIZE(question), L"This help page wants to start a program:\n\n%s %s\n\nStart it?", program, arguments ? arguments : L"");
			if (MessageBoxW(owner->handle, question, L"HTML Help", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
				ShellExecuteW(owner->handle, L"open", program, arguments, NULL, SW_SHOWNORMAL);
		} else if (there) {
			SetForegroundWindow(there);
		}
		if (there && parts) {
			const WCHAR *const word = StrChrW(parts + 1, ','), *const value = word ? StrChrW(word + 1, ',') : NULL;
			const UINT message = StrToIntW(parts + 1);
			/* Only commands of a menu are passed on. */
			if (message == WM_COMMAND || message == WM_SYSCOMMAND)
				PostMessageW(there, message, word ? StrToIntW(word + 1) : 0, value ? StrToIntW(value + 1) : 0);
		}
		release_memory(first);
	}
}

/* ---- the button ---- */

static WNDPROC button_before;

static LRESULT CALLBACK holder_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	button *const self = (button *)GetWindowLongPtrW(handle, GWLP_USERDATA);
	if (message == WM_LBUTTONUP && self && GetCapture() == handle) {
		RECT box;
		const POINT at = {(short)LOWORD(value), (short)HIWORD(value)};
		CallWindowProcW(button_before, handle, message, word, value);
		GetClientRect(handle, &box);
		if (PtInRect(&box, at)) {
			InterlockedIncrement(&self->references);
			press(self);
			drop(self);
		}
		return 0;
	}
	if (message == WM_KEYUP && word == VK_SPACE && self)
		press(self);
	return CallWindowProcW(button_before, handle, message, word, value);
}

static HRESULT WINAPI object_SetClientSite(IOleObject *face, IOleClientSite *client)
{
	button *const self = OWN(face, object);
	if (client)
		IOleClientSite_AddRef(client);
	if (self->client)
		IOleClientSite_Release(self->client);
	self->client = client;
	return S_OK;
}

static HRESULT WINAPI object_GetClientSite(IOleObject *face, IOleClientSite **out)
{
	if ((*out = OWN(face, object)->client))
		IOleClientSite_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI object_SetHostNames(IOleObject *face, LPCOLESTR program, LPCOLESTR document) { return S_OK; }

static HRESULT WINAPI object_Close(IOleObject *face, DWORD option)
{
	leave_place(OWN(face, object));
	return S_OK;
}

static HRESULT WINAPI object_SetMoniker(IOleObject *face, DWORD which, IMoniker *moniker) { return E_NOTIMPL; }
static HRESULT WINAPI object_GetMoniker(IOleObject *face, DWORD assign, DWORD which, IMoniker **out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI object_InitFromData(IOleObject *face, IDataObject *data, BOOL creation, DWORD reserved) { return E_NOTIMPL; }
static HRESULT WINAPI object_GetClipboardData(IOleObject *face, DWORD reserved, IDataObject **out) { return *out = NULL, E_NOTIMPL; }

static HRESULT WINAPI object_DoVerb(IOleObject *face, LONG verb, LPMSG message, IOleClientSite *client, LONG index, HWND parent, LPCRECT box)
{
	button *const self = OWN(face, object);
	const BOOL hidden = !self->command || (self->flags && !lstrcmpiW(self->flags, L"hidden"));
	if (verb == OLEIVERB_HIDE) {
		if (self->window)
			ShowWindow(self->window, SW_HIDE);
		return S_OK;
	}
	if (self->window || hidden)
		return S_OK;
	if (!self->client || !box || FAILED(IOleClientSite_QueryInterface(self->client, &IID_IOleInPlaceSite, (void **)&self->held)))
		return E_FAIL;
	IOleInPlaceSite_OnInPlaceActivate(self->held);
	self->window = CreateWindowExW(0, L"Button", self->text ? self->text : L"Related Topics", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, box->left, box->top,
		box->right - box->left, box->bottom - box->top, parent, NULL, module, NULL);
	if (!self->window)
		return E_FAIL;
	SendMessageW(self->window, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);
	SetWindowLongPtrW(self->window, GWLP_USERDATA, (LONG_PTR)self);
	button_before = (WNDPROC)SetWindowLongPtrW(self->window, GWLP_WNDPROC, (LONG_PTR)holder_proc);
	return S_OK;
}

static HRESULT WINAPI object_EnumVerbs(IOleObject *face, IEnumOLEVERB **out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI object_Update(IOleObject *face) { return S_OK; }
static HRESULT WINAPI object_IsUpToDate(IOleObject *face) { return S_OK; }

static const CLSID own_class = {0xadb880a6, 0xd8ff, 0x11cf, {0x93, 0x77, 0x00, 0xaa, 0x00, 0x3b, 0x7a, 0x11}};

static HRESULT WINAPI object_GetUserClassID(IOleObject *face, CLSID *out) { return *out = own_class, S_OK; }
static HRESULT WINAPI object_GetUserType(IOleObject *face, DWORD form, LPOLESTR *out) { return OLE_S_USEREG; }
static HRESULT WINAPI object_SetExtent(IOleObject *face, DWORD aspect, SIZEL *size) { return OWN(face, object)->extent = *size, S_OK; }
static HRESULT WINAPI object_GetExtent(IOleObject *face, DWORD aspect, SIZEL *size) { return *size = OWN(face, object)->extent, S_OK; }
static HRESULT WINAPI object_Advise(IOleObject *face, IAdviseSink *sink, DWORD *cookie) { return *cookie = 0, OLE_E_ADVISENOTSUPPORTED; }
static HRESULT WINAPI object_Unadvise(IOleObject *face, DWORD cookie) { return OLE_E_NOCONNECTION; }
static HRESULT WINAPI object_EnumAdvise(IOleObject *face, IEnumSTATDATA **out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI object_GetMiscStatus(IOleObject *face, DWORD aspect, DWORD *out) { return *out = OLEMISC_SETCLIENTSITEFIRST | OLEMISC_INSIDEOUT | OLEMISC_ACTIVATEWHENVISIBLE, S_OK; }
static HRESULT WINAPI object_SetColorScheme(IOleObject *face, LOGPALETTE *palette) { return E_NOTIMPL; }

static IOleObjectVtbl object_methods = {object_QueryInterface, object_AddRef, object_Release, object_SetClientSite, object_GetClientSite, object_SetHostNames,
	object_Close, object_SetMoniker, object_GetMoniker, object_InitFromData, object_GetClipboardData, object_DoVerb, object_EnumVerbs, object_Update,
	object_IsUpToDate, object_GetUserClassID, object_GetUserType, object_SetExtent, object_GetExtent, object_Advise, object_Unadvise, object_EnumAdvise,
	object_GetMiscStatus, object_SetColorScheme};

static HRESULT WINAPI place_GetWindow(IOleInPlaceObject *face, HWND *out) { return (*out = OWN(face, place)->window) ? S_OK : E_FAIL; }
static HRESULT WINAPI place_ContextSensitiveHelp(IOleInPlaceObject *face, BOOL enter) { return E_NOTIMPL; }
static HRESULT WINAPI place_InPlaceDeactivate(IOleInPlaceObject *face) { return leave_place(OWN(face, place)), S_OK; }
static HRESULT WINAPI place_UIDeactivate(IOleInPlaceObject *face) { return S_OK; }

static HRESULT WINAPI place_SetObjectRects(IOleInPlaceObject *face, LPCRECT box, LPCRECT clip)
{
	const HWND window = OWN(face, place)->window;
	if (window)
		MoveWindow(window, box->left, box->top, box->right - box->left, box->bottom - box->top, TRUE);
	return S_OK;
}

static HRESULT WINAPI place_ReactivateAndUndo(IOleInPlaceObject *face) { return E_NOTIMPL; }

static IOleInPlaceObjectVtbl place_methods = {place_QueryInterface, place_AddRef, place_Release, place_GetWindow, place_ContextSensitiveHelp,
	place_InPlaceDeactivate, place_UIDeactivate, place_SetObjectRects, place_ReactivateAndUndo};

static HRESULT WINAPI bag_GetClassID(IPersistPropertyBag *face, CLSID *out) { return *out = own_class, S_OK; }
static HRESULT WINAPI bag_InitNew(IPersistPropertyBag *face) { return S_OK; }

static WCHAR *read_value(IPropertyBag *bag, const WCHAR *name)
{
	VARIANT value;
	WCHAR *made = NULL;
	value.vt = VT_BSTR;
	value.bstrVal = NULL;
	if (SUCCEEDED(IPropertyBag_Read(bag, name, &value, NULL)) && value.vt == VT_BSTR && value.bstrVal)
		made = copy_text(value.bstrVal);
	VariantClear(&value);
	return made;
}

static HRESULT WINAPI bag_Load(IPersistPropertyBag *face, IPropertyBag *bag, IErrorLog *log)
{
	button *const self = OWN(face, bag);
	WCHAR name[16], *text;
	int index;
	release_memory(self->command);
	release_memory(self->flags);
	self->command = read_value(bag, L"Command");
	self->flags = read_value(bag, L"Flags");
	/* "Text:Related Topics", or a picture, which the words stand for here. */
	if ((text = read_value(bag, L"Button"))) {
		release_memory(self->text);
		self->text = copy_text(!StrCmpNIW(text, L"Text:", 5) ? text + 5 : L"Related Topics");
	}
	release_memory(text);
	if (!StrCmpNIW(self->command ? self->command : L"", L"Close", 5) && !self->text)
		self->text = copy_text(L"Close");
	for (index = 0; index < ARRAYSIZE(self->items); ++index) {
		wsprintfW(name, L"Item%d", index + 1);
		release_memory(self->items[index]);
		self->items[index] = read_value(bag, name);
	}
	return S_OK;
}

static HRESULT WINAPI bag_Save(IPersistPropertyBag *face, IPropertyBag *bag, BOOL clear, BOOL all) { return S_OK; }

static IPersistPropertyBagVtbl bag_methods = {bag_QueryInterface, bag_AddRef, bag_Release, bag_GetClassID, bag_InitNew, bag_Load, bag_Save};

static HRESULT WINAPI names_GetTypeInfoCount(IDispatch *face, UINT *count) { return *count = 0, S_OK; }
static HRESULT WINAPI names_GetTypeInfo(IDispatch *face, UINT index, LCID locale, ITypeInfo **out) { return *out = NULL, DISP_E_BADINDEX; }

static HRESULT WINAPI names_GetIDsOfNames(IDispatch *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids)
{
	if (count != 1)
		return DISP_E_UNKNOWNNAME;
	*ids = !lstrcmpiW(*names, L"HHClick") || !lstrcmpiW(*names, L"Click") ? ID_CLICK : !lstrcmpiW(*names, L"Text") ? ID_TEXT : DISPID_UNKNOWN;
	return *ids == DISPID_UNKNOWN ? DISP_E_UNKNOWNNAME : S_OK;
}

static HRESULT WINAPI names_Invoke(IDispatch *face, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info,
	UINT *wrong)
{
	button *const self = OWN(face, names);
	if (out)
		VariantInit(out);
	if (id == ID_CLICK && flags & DISPATCH_METHOD) {
		InterlockedIncrement(&self->references);
		press(self);
		drop(self);
		return S_OK;
	}
	if (id == ID_TEXT && flags & DISPATCH_PROPERTYGET && out) {
		out->vt = VT_BSTR;
		out->bstrVal = SysAllocString(self->text ? self->text : L"");
		return S_OK;
	}
	return DISP_E_MEMBERNOTFOUND;
}

static IDispatchVtbl names_methods = {names_QueryInterface, names_AddRef, names_Release, names_GetTypeInfoCount, names_GetTypeInfo, names_GetIDsOfNames, names_Invoke};

static HRESULT WINAPI safety_Get(IObjectSafety *face, REFIID riid, DWORD *supported, DWORD *enabled)
{
	*supported = *enabled = INTERFACESAFE_FOR_UNTRUSTED_CALLER | INTERFACESAFE_FOR_UNTRUSTED_DATA;
	return S_OK;
}

static HRESULT WINAPI safety_Set(IObjectSafety *face, REFIID riid, DWORD mask, DWORD enabled)
{
	return mask & ~(DWORD)(INTERFACESAFE_FOR_UNTRUSTED_CALLER | INTERFACESAFE_FOR_UNTRUSTED_DATA) ? E_FAIL : S_OK;
}

static IObjectSafetyVtbl safety_methods = {safety_QueryInterface, safety_AddRef, safety_Release, safety_Get, safety_Set};

HRESULT create_button(IUnknown *outer, REFIID riid, void **out)
{
	button *const made = outer ? NULL : allocate(sizeof *made);
	HRESULT status;
	*out = NULL;
	if (!made)
		return outer ? CLASS_E_NOAGGREGATION : E_OUTOFMEMORY;
	made->object.lpVtbl = &object_methods;
	made->place.lpVtbl = &place_methods;
	made->bag.lpVtbl = &bag_methods;
	made->names.lpVtbl = &names_methods;
	made->safety.lpVtbl = &safety_methods;
	made->references = 1;
	InterlockedIncrement(&objects);
	status = query(made, riid, out);
	drop(made);
	return status;
}
