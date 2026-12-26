/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell automation component: FolderItem, what can be done with one, and the shortcut one may be. */
#include "shelldisp.h"
#include <propsys.h>
#include <propvarutil.h>

typedef struct {
	thing base;
	place *what;
} item;

static HRESULT WINAPI give_application(void *self, IDispatch **out) { return out ? shell_create(out) : E_INVALIDARG; }

/* ---- verbs ---- */

HRESULT run_verb(const place *what, const WCHAR *verb, const WCHAR *arguments)
{
	WCHAR *const path = place_path(what);
	SHELLEXECUTEINFOW how = {.cbSize = sizeof how, .fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC, .lpVerb = verb && *verb ? verb : NULL, .lpFile = path, .lpParameters = arguments,
		.nShow = SW_SHOWNORMAL};
	HRESULT status = S_OK;
	if (!path)
		return E_OUTOFMEMORY;
	if (verb && !lstrcmpiW(verb, L"delete")) {
		const SIZE_T size = ((SIZE_T)lstrlenW(path) + 2) * sizeof(WCHAR);
		WCHAR *const doubled = allocate(size);
		SHFILEOPSTRUCTW gone = {NULL, FO_DELETE, doubled, NULL, FOF_ALLOWUNDO};
		if (doubled)
			lstrcpyW(doubled, path);
		status = doubled && !SHFileOperationW(&gone) ? S_OK : E_FAIL;
		release_memory(doubled);
	} else if (verb && !lstrcmpiW(verb, L"properties")) {
		status = SHObjectProperties(NULL, SHOP_FILEPATH, path, NULL) ? S_OK : E_FAIL;
	} else if (!ShellExecuteExW(&how)) {
		status = HRESULT_FROM_WIN32(GetLastError());
	}
	release_memory(path);
	return status;
}

typedef struct {
	thing base;
	place *what;
	WCHAR *title, *verb;
} choice;

static HRESULT WINAPI choice_Parent(void *self, IDispatch **out) { return out ? *out = NULL, E_NOTIMPL : E_INVALIDARG; }
static HRESULT WINAPI choice_Name(choice *self, BSTR *out) { return give_text(out, self->title); }
static HRESULT WINAPI choice_DoIt(choice *self) { return run_verb(self->what, self->verb, NULL); }

static void choice_end(thing *base)
{
	choice *const self = (choice *)base;
	place_free(self->what);
	release_memory(self->title);
	release_memory(self->verb);
}

static void *const choice_methods[] = {BASE, give_application, choice_Parent, choice_Name, choice_DoIt};
static const member choice_members[] = {{L"Application", 7, DISPATCH_PROPERTYGET, "", 'u'}, {L"Parent", 8, DISPATCH_PROPERTYGET, "", 'u'},
	{L"Name", 9, DISPATCH_PROPERTYGET, "", 's'}, {L"DoIt", 10, DISPATCH_METHOD, "", 0}};
static const thing_kind choice_kind = {{&IID_FolderItemVerb}, choice_members, ARRAYSIZE(choice_members), choice_end, NULL, L"Name", .type = L"FolderItemVerb"};

typedef struct {
	thing base;
	IDispatch *all[32];
	int count;
} choices;

static void add_choice(choices *self, const place *what, const WCHAR *title, const WCHAR *verb)
{
	choice *const made = self->count < (int)ARRAYSIZE(self->all) ? thing_new(sizeof *made, choice_methods, &choice_kind) : NULL;
	if (!made)
		return;
	made->what = place_copy(what);
	made->title = text_of(title);
	made->verb = text_of(verb);
	self->all[self->count++] = (IDispatch *)made;
}

/* What the shell's own menu for the item offers, by its titles and the names of the verbs behind them. */
static void read_menu(choices *self, const place *what)
{
	const HMENU menu = CreatePopupMenu();
	IContextMenu *offers;
	int index;
	if (what->item && SUCCEEDED(IShellItem_BindToHandler(what->item, NULL, &BHID_SFUIObject, &IID_IContextMenu, (void **)&offers))) {
		if (SUCCEEDED(IContextMenu_QueryContextMenu(offers, menu, 0, 1, 0x7fff, CMF_NORMAL)))
			for (index = 0; index < GetMenuItemCount(menu); ++index) {
				WCHAR title[128], verb[64] = L"";
				const UINT number = GetMenuItemID(menu, index);
				if (!number || number == ~0U || !GetMenuStringW(menu, (UINT)index, title, ARRAYSIZE(title), MF_BYPOSITION) ||
					FAILED(IContextMenu_GetCommandString(offers, number - 1, GCS_VERBW, NULL, (char *)verb, ARRAYSIZE(verb))) || !*verb)
					continue;
				add_choice(self, what, title, verb);
			}
		IContextMenu_Release(offers);
	}
	DestroyMenu(menu);
}

static HRESULT WINAPI choices_Count(choices *self, LONG *out) { return out ? *out = self->count, S_OK : E_INVALIDARG; }

static HRESULT WINAPI choices_Item(choices *self, VARIANT which, IDispatch **out)
{
	const LONG index = given_number(&which, -1);
	if (!out)
		return E_INVALIDARG;
	*out = index >= 0 && index < self->count ? self->all[index] : NULL;
	if (!*out)
		return S_FALSE;
	IDispatch_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI choices_NewEnum(choices *self, IUnknown **out)
{
	IDispatch **const all = allocate((SIZE_T)(self->count + 1) * sizeof *all);
	int index;
	if (!all)
		return E_OUTOFMEMORY;
	for (index = 0; index < self->count; ++index) {
		all[index] = self->all[index];
		IDispatch_AddRef(all[index]);
	}
	return list_objects(all, index, out);
}

static void choices_end(thing *base)
{
	choices *const self = (choices *)base;
	while (self->count) {
		IDispatch *const last = self->all[--self->count];
		IDispatch_Release(last);
	}
}

static void *const choices_methods[] = {BASE, choices_Count, give_application, choice_Parent, choices_Item, choices_NewEnum};
static const member choices_members[] = {{L"Count", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"Application", 8, DISPATCH_PROPERTYGET, "", 'u'},
	{L"Parent", 9, DISPATCH_PROPERTYGET, "", 'u'}, {L"Item", 10, DISPATCH_METHOD, "v", 'u', 1}, {L"_NewEnum", 11, DISPATCH_METHOD, "", 'u'}};
static const thing_kind choices_kind = {{&IID_FolderItemVerbs}, choices_members, ARRAYSIZE(choices_members), choices_end, .type = L"FolderItemVerbs"};

HRESULT verbs_create(const place *what, IDispatch **out)
{
	choices *const made = thing_new(sizeof *made, choices_methods, &choices_kind);
	*out = (IDispatch *)made;
	if (!made)
		return E_OUTOFMEMORY;
	read_menu(made, what);
	return S_OK;
}

/* ---- shortcuts ---- */

typedef struct {
	thing base;
	IShellLinkW *link;
	WCHAR *file;
} shortcut;

#define LINK_TEXT(name, method, size) \
	static HRESULT WINAPI name(shortcut *self, BSTR *out) \
	{ \
		WCHAR text[size] = L""; \
		const HRESULT status = method; \
		return FAILED(status) ? status : give_text(out, text); \
	}

LINK_TEXT(link_Path, IShellLinkW_GetPath(self->link, text, ARRAYSIZE(text), NULL, 0), MAX_PATH)
LINK_TEXT(link_Description, IShellLinkW_GetDescription(self->link, text, ARRAYSIZE(text)), 1024)
LINK_TEXT(link_WorkingDirectory, IShellLinkW_GetWorkingDirectory(self->link, text, ARRAYSIZE(text)), MAX_PATH)
LINK_TEXT(link_Arguments, IShellLinkW_GetArguments(self->link, text, ARRAYSIZE(text)), 1024)

static const WCHAR *plain(BSTR text) { return text ? text : L""; }
static HRESULT WINAPI link_set_Path(shortcut *self, BSTR text) { return IShellLinkW_SetPath(self->link, plain(text)); }
static HRESULT WINAPI link_set_Description(shortcut *self, BSTR text) { return IShellLinkW_SetDescription(self->link, plain(text)); }
static HRESULT WINAPI link_set_WorkingDirectory(shortcut *self, BSTR text) { return IShellLinkW_SetWorkingDirectory(self->link, plain(text)); }
static HRESULT WINAPI link_set_Arguments(shortcut *self, BSTR text) { return IShellLinkW_SetArguments(self->link, plain(text)); }

static HRESULT WINAPI link_Hotkey(shortcut *self, int *out)
{
	WORD key = 0;
	const HRESULT status = IShellLinkW_GetHotkey(self->link, &key);
	*out = key;
	return status;
}

static HRESULT WINAPI link_set_Hotkey(shortcut *self, int key) { return IShellLinkW_SetHotkey(self->link, (WORD)key); }
static HRESULT WINAPI link_ShowCommand(shortcut *self, int *out) { return IShellLinkW_GetShowCmd(self->link, out); }
static HRESULT WINAPI link_set_ShowCommand(shortcut *self, int show) { return IShellLinkW_SetShowCmd(self->link, show); }
static HRESULT WINAPI link_Resolve(shortcut *self, int flags) { return IShellLinkW_Resolve(self->link, NULL, (DWORD)flags); }

static HRESULT WINAPI link_GetIconLocation(shortcut *self, BSTR *path, int *index)
{
	WCHAR text[MAX_PATH] = L"";
	const HRESULT status = IShellLinkW_GetIconLocation(self->link, text, MAX_PATH, index);
	return FAILED(status) ? status : give_text(path, text);
}

static HRESULT WINAPI link_SetIconLocation(shortcut *self, BSTR path, int index) { return IShellLinkW_SetIconLocation(self->link, plain(path), index); }

static HRESULT WINAPI link_Save(shortcut *self, VARIANT where)
{
	const WCHAR *const path = given_text(&where);
	IPersistFile *file;
	HRESULT status = IShellLinkW_QueryInterface(self->link, &IID_IPersistFile, (void **)&file);
	if (FAILED(status))
		return status;
	status = IPersistFile_Save(file, path && *path ? path : self->file, TRUE);
	IPersistFile_Release(file);
	return status;
}

static HRESULT WINAPI link_Target(shortcut *self, IDispatch **out)
{
	WCHAR text[MAX_PATH] = L"";
	place *target;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	IShellLinkW_GetPath(self->link, text, MAX_PATH, NULL, 0);
	target = place_named(text);
	return target ? item_create(target, out) : S_FALSE;
}

static void link_end(thing *base)
{
	shortcut *const self = (shortcut *)base;
	if (self->link)
		IShellLinkW_Release(self->link);
	release_memory(self->file);
}

static void *const link_methods[] = {BASE, link_Path, link_set_Path, link_Description, link_set_Description, link_WorkingDirectory, link_set_WorkingDirectory, link_Arguments,
	link_set_Arguments, link_Hotkey, link_set_Hotkey, link_ShowCommand, link_set_ShowCommand, link_Resolve, link_GetIconLocation, link_SetIconLocation, link_Save, link_Target};
static const member link_members[] = {{L"Path", 7, DISPATCH_PROPERTYGET, "", 's'}, {L"Path", 8, DISPATCH_PROPERTYPUT, "s", 0}, {L"Description", 9, DISPATCH_PROPERTYGET, "", 's'},
	{L"Description", 10, DISPATCH_PROPERTYPUT, "s", 0}, {L"WorkingDirectory", 11, DISPATCH_PROPERTYGET, "", 's'}, {L"WorkingDirectory", 12, DISPATCH_PROPERTYPUT, "s", 0},
	{L"Arguments", 13, DISPATCH_PROPERTYGET, "", 's'}, {L"Arguments", 14, DISPATCH_PROPERTYPUT, "s", 0}, {L"Hotkey", 15, DISPATCH_PROPERTYGET, "", 'l'},
	{L"Hotkey", 16, DISPATCH_PROPERTYPUT, "l", 0}, {L"ShowCommand", 17, DISPATCH_PROPERTYGET, "", 'l'}, {L"ShowCommand", 18, DISPATCH_PROPERTYPUT, "l", 0},
	{L"Resolve", 19, DISPATCH_METHOD, "l", 0}, {L"SetIconLocation", 21, DISPATCH_METHOD, "sl", 0}, {L"Save", 22, DISPATCH_METHOD, "v", 0, 1},
	{L"Target", 23, DISPATCH_PROPERTYGET, "", 'u'}};
static const thing_kind link_kind = {{&IID_IShellLinkDual, &IID_IShellLinkDual2}, link_members, ARRAYSIZE(link_members), link_end, NULL, L"Path", .type = L"IShellLinkDual2"};

HRESULT link_create(const WCHAR *path, IDispatch **out)
{
	shortcut *const made = thing_new(sizeof *made, link_methods, &link_kind);
	IPersistFile *file;
	HRESULT status;
	*out = NULL;
	if (!made)
		return E_OUTOFMEMORY;
	made->file = text_of(path);
	status = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&made->link);
	if (SUCCEEDED(status) && SUCCEEDED(status = IShellLinkW_QueryInterface(made->link, &IID_IPersistFile, (void **)&file))) {
		status = IPersistFile_Load(file, path, STGM_READ);
		IPersistFile_Release(file);
	}
	if (FAILED(status))
		thing_Release(made);
	else
		*out = (IDispatch *)made;
	return status;
}

/* ---- FolderItem ---- */

static HRESULT WINAPI item_Parent(item *self, IDispatch **out)
{
	place *parent;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	parent = place_parent(self->what);
	return parent ? folder_create(parent, out) : S_FALSE;
}

static HRESULT give_and_release(BSTR *out, WCHAR *text)
{
	const HRESULT status = give_text(out, text);
	release_memory(text);
	return status;
}

static HRESULT WINAPI item_Name(item *self, BSTR *out) { return give_and_release(out, place_name(self->what, TRUE)); }
static HRESULT WINAPI item_Path(item *self, BSTR *out) { return give_and_release(out, place_path(self->what)); }

static HRESULT WINAPI item_set_Name(item *self, BSTR name)
{
	WCHAR *path, *target;
	HRESULT status = E_OUTOFMEMORY;
	place *renamed;
	if (!name || !*name)
		return E_INVALIDARG;
	if (!self->what->item)
		return E_NOTIMPL;
	path = place_path(self->what);
	target = path ? text_of(path) : NULL;
	if (target) {
		WCHAR *whole;
		PathRemoveFileSpecW(target);
		whole = joined(target, L'\\', name);
		status = whole && MoveFileW(path, whole) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
		if (SUCCEEDED(status) && (renamed = place_named(whole))) {
			place_free(self->what);
			self->what = renamed;
		}
		release_memory(whole);
	}
	release_memory(path);
	release_memory(target);
	return status;
}

static HRESULT WINAPI item_GetLink(item *self, IDispatch **out)
{
	WCHAR *path;
	HRESULT status;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!(place_attributes(self->what) & SFGAO_LINK))
		return E_NOTIMPL;
	path = place_path(self->what);
	status = path ? link_create(path, out) : E_OUTOFMEMORY;
	release_memory(path);
	return status;
}

static HRESULT WINAPI item_GetFolder(item *self, IDispatch **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return self->what->folder || (self->what->archive && !*self->what->inner) ? folder_create(place_copy(self->what), out) : E_NOTIMPL;
}

static HRESULT give_flag(VARIANT_BOOL *out, BOOL value) { return out ? *out = value ? VARIANT_TRUE : VARIANT_FALSE, S_OK : E_INVALIDARG; }
static HRESULT WINAPI item_IsLink(item *self, VARIANT_BOOL *out) { return give_flag(out, place_attributes(self->what) & SFGAO_LINK); }
static HRESULT WINAPI item_IsFolder(item *self, VARIANT_BOOL *out) { return give_flag(out, self->what->folder || (self->what->archive && !*self->what->inner)); }
static HRESULT WINAPI item_IsFileSystem(item *self, VARIANT_BOOL *out) { return give_flag(out, place_attributes(self->what) & SFGAO_FILESYSTEM); }
static HRESULT WINAPI item_IsBrowsable(item *self, VARIANT_BOOL *out) { return give_flag(out, place_attributes(self->what) & SFGAO_BROWSABLE); }

static HRESULT WINAPI item_ModifyDate(item *self, DATE *out)
{
	WIN32_FILE_ATTRIBUTE_DATA details;
	FILETIME local;
	SYSTEMTIME parts;
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	if (place_details(self->what, &details) && FileTimeToLocalFileTime(&details.ftLastWriteTime, &local) && FileTimeToSystemTime(&local, &parts))
		SystemTimeToVariantTime(&parts, out);
	return S_OK;
}

static HRESULT WINAPI item_set_ModifyDate(item *self, DATE when)
{
	WCHAR *const path = place_path(self->what);
	FILETIME local, changed;
	SYSTEMTIME parts;
	HRESULT status = E_INVALIDARG;
	HANDLE file;
	if (path && self->what->item && VariantTimeToSystemTime(when, &parts) && SystemTimeToFileTime(&parts, &local) && LocalFileTimeToFileTime(&local, &changed)) {
		file = CreateFileW(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
		status = file != INVALID_HANDLE_VALUE && SetFileTime(file, NULL, NULL, &changed) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
		if (file != INVALID_HANDLE_VALUE)
			CloseHandle(file);
	}
	release_memory(path);
	return status;
}

static HRESULT WINAPI item_Size(item *self, LONG *out)
{
	WIN32_FILE_ATTRIBUTE_DATA details;
	if (!out)
		return E_INVALIDARG;
	*out = !self->what->folder && place_details(self->what, &details) ? (LONG)details.nFileSizeLow : 0;
	return S_OK;
}

static HRESULT WINAPI item_Type(item *self, BSTR *out)
{
	WCHAR text[80];
	place_kind(self->what, text, ARRAYSIZE(text));
	return give_text(out, text);
}

static HRESULT WINAPI item_Verbs(item *self, IDispatch **out) { return out ? verbs_create(self->what, out) : E_INVALIDARG; }

static HRESULT WINAPI item_InvokeVerbEx(item *self, VARIANT verb, VARIANT arguments)
{
	const WCHAR *const name = given_text(&verb);
	IDispatch *offers;
	int index;
	/* A script may say the title of the menu as well as the name behind it. */
	if (name && *name && SUCCEEDED(verbs_create(self->what, &offers))) {
		const choices *const all = (const choices *)offers;
		HRESULT status = S_FALSE;
		for (index = 0; index < all->count && status == S_FALSE; ++index) {
			const choice *const one = (const choice *)all->all[index];
			if (one->title && !lstrcmpiW(one->title, name))
				status = run_verb(one->what, one->verb, given_text(&arguments));
		}
		IDispatch_Release(offers);
		if (status != S_FALSE)
			return S_OK;
	}
	run_verb(self->what, name, given_text(&arguments));
	return S_OK;
}

static HRESULT WINAPI item_InvokeVerb(item *self, VARIANT verb)
{
	VARIANT none;
	none.vt = VT_EMPTY;
	return item_InvokeVerbEx(self, verb, none);
}

static HRESULT WINAPI item_ExtendedProperty(item *self, BSTR name, VARIANT *out)
{
	WCHAR *const path = place_path(self->what);
	IPropertyStore *store;
	PROPERTYKEY key;
	PROPVARIANT value;
	HRESULT status;
	if (!out)
		return E_INVALIDARG;
	out->vt = VT_EMPTY;
	PropVariantInit(&value);
	status = !path ? E_OUTOFMEMORY : !name ? E_INVALIDARG : PSGetPropertyKeyFromName(name, &key);
	if (SUCCEEDED(status) && SUCCEEDED(status = SHGetPropertyStoreFromParsingName(path, NULL, GPS_DEFAULT, &IID_IPropertyStore, (void **)&store))) {
		if (SUCCEEDED(status = IPropertyStore_GetValue(store, &key, &value))) {
			status = PropVariantToVariant(&value, out);
			PropVariantClear(&value);
		}
		IPropertyStore_Release(store);
	}
	release_memory(path);
	/* A property it does not have is empty. */
	return status == E_OUTOFMEMORY || status == E_INVALIDARG ? status : S_OK;
}

static void *const item_methods[] = {BASE, give_application, item_Parent, item_Name, item_set_Name, item_Path, item_GetLink, item_GetFolder, item_IsLink, item_IsFolder,
	item_IsFileSystem, item_IsBrowsable, item_ModifyDate, item_set_ModifyDate, item_Size, item_Type, item_Verbs, item_InvokeVerb, item_InvokeVerbEx, item_ExtendedProperty};
static const member item_members[] = {{L"Application", 7, DISPATCH_PROPERTYGET, "", 'u'}, {L"Parent", 8, DISPATCH_PROPERTYGET, "", 'u'}, {L"Name", 9, DISPATCH_PROPERTYGET, "", 's'},
	{L"Name", 10, DISPATCH_PROPERTYPUT, "s", 0}, {L"Path", 11, DISPATCH_PROPERTYGET, "", 's'}, {L"GetLink", 12, DISPATCH_PROPERTYGET, "", 'u'},
	{L"GetFolder", 13, DISPATCH_PROPERTYGET, "", 'u'}, {L"IsLink", 14, DISPATCH_PROPERTYGET, "", 'b'}, {L"IsFolder", 15, DISPATCH_PROPERTYGET, "", 'b'},
	{L"IsFileSystem", 16, DISPATCH_PROPERTYGET, "", 'b'}, {L"IsBrowsable", 17, DISPATCH_PROPERTYGET, "", 'b'}, {L"ModifyDate", 18, DISPATCH_PROPERTYGET, "", 'd'},
	{L"ModifyDate", 19, DISPATCH_PROPERTYPUT, "d", 0}, {L"Size", 20, DISPATCH_PROPERTYGET, "", 'l'}, {L"Type", 21, DISPATCH_PROPERTYGET, "", 's'},
	{L"Verbs", 22, DISPATCH_METHOD, "", 'u'}, {L"InvokeVerb", 23, DISPATCH_METHOD, "v", 0, 1}, {L"InvokeVerbEx", 24, DISPATCH_METHOD, "vv", 0, 2},
	{L"ExtendedProperty", 25, DISPATCH_METHOD, "s", 'v'}};

static void item_end(thing *self) { place_free(((item *)self)->what); }

static const thing_kind item_kind = {{&IID_FolderItem, &IID_FolderItem2}, item_members, ARRAYSIZE(item_members), item_end, NULL, L"Name", .type = L"FolderItem2"};

HRESULT item_create(place *what, IDispatch **out)
{
	item *const made = what ? thing_new(sizeof *made, item_methods, &item_kind) : NULL;
	*out = (IDispatch *)made;
	if (!made) {
		place_free(what);
		return E_OUTOFMEMORY;
	}
	made->what = what;
	return S_OK;
}

const place *item_place(IUnknown *object)
{
	return object && *(void *const *)object == (const void *)item_methods ? ((const item *)object)->what : NULL;
}
