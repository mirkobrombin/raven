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
