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
