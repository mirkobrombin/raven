/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: what downloads and installs the updates that a search found. As none are found, both have nothing they could start with. */
#include "wuapi.h"

/* What either starts with: updates it was given, at least one of them. */
static HRESULT ready(IDispatch *updates)
{
	LONG count = 0;
	HRESULT status;
	if (!updates)
		return WU_E_NOT_INITIALIZED;
	status = list_count(updates, &count);
	return FAILED(status) ? status : count ? WU_E_NOT_SUPPORTED : E_INVALIDARG;
}

/* ---- the downloader ---- */

typedef struct {
	thing base;
	BSTR client;
	IDispatch *updates;
	VARIANT_BOOL forced;
	LONG priority;
} downloader;

static void downloader_end(thing *base)
{
	downloader *const self = (downloader *)base;
	SysFreeString(self->client);
	set_object(&self->updates, NULL);
}

KEEPS_TEXT(downloader, ClientApplicationID, client)
KEEPS_FLAG(downloader, IsForced, forced)
KEEPS_OBJECT(downloader, Updates, updates)

static HRESULT WINAPI downloader_get_Priority(downloader *self, LONG *out) { return out ? (*out = self->priority, S_OK) : E_POINTER; }

/* Up to the extra high one of newer systems. */
static HRESULT WINAPI downloader_put_Priority(downloader *self, LONG value) { return value < dpLow || value > dpHigh + 1 ? E_INVALIDARG : (self->priority = value, S_OK); }

static HRESULT WINAPI downloader_BeginDownload(downloader *self, IUnknown *progress, IUnknown *callback, VARIANT state, IDispatch **out)
{
	return out ? (*out = NULL, ready(self->updates)) : E_POINTER;
}

static HRESULT WINAPI downloader_Download(downloader *self, IDispatch **out) { return out ? (*out = NULL, ready(self->updates)) : E_POINTER; }
static HRESULT WINAPI downloader_EndDownload(downloader *self, IDispatch *job, IDispatch **out) { return !job || !out ? E_POINTER : (*out = NULL, E_INVALIDARG); }

static const void *const downloader_methods[] = {BASE, (void *)downloader_get_ClientApplicationID, (void *)downloader_put_ClientApplicationID,
	(void *)downloader_get_IsForced, (void *)downloader_put_IsForced, (void *)downloader_get_Priority, (void *)downloader_put_Priority,
	(void *)downloader_get_Updates, (void *)downloader_put_Updates, (void *)downloader_BeginDownload, (void *)downloader_Download,
	(void *)downloader_EndDownload};
static const thing_kind downloader_kind = {{&IID_IUpdateDownloader}, downloader_members, ARRAYSIZE(downloader_members), downloader_end, .type = L"IUpdateDownloader"};

HRESULT downloader_new(BSTR client, IDispatch **out)
{
	downloader *const made = thing_new(sizeof *made, downloader_methods, &downloader_kind);
	if (made) {
		made->priority = dpHigh;
		set_text(&made->client, client);
	}
	return give_new(made, out);
}

HRESULT downloader_create(IDispatch **out) { return downloader_new(NULL, out); }

/* ---- the installer ---- */

typedef struct {
	thing base;
	BSTR client;
	IDispatch *updates;
	IUnknown *window;
	HWND parent;
	VARIANT_BOOL forced, prompts, quiet, close;
} installer;

static void installer_end(thing *base)
{
	installer *const self = (installer *)base;
	SysFreeString(self->client);
	set_object(&self->updates, NULL);
	set_object((IDispatch **)&self->window, NULL);
}

KEEPS_TEXT(installer, ClientApplicationID, client)
KEEPS_FLAG(installer, IsForced, forced)
KEEPS_FLAG(installer, AllowSourcePrompts, prompts)
KEEPS_FLAG(installer, ForceQuiet, quiet)
KEEPS_FLAG(installer, AttemptCloseAppsIfNecessary, close)
KEEPS_OBJECT(installer, Updates, updates)

static HRESULT WINAPI installer_get_ParentHwnd(installer *self, HWND *out) { return out ? (*out = self->parent, S_OK) : E_POINTER; }
static HRESULT WINAPI installer_put_ParentHwnd(installer *self, HWND value) { return self->parent = value, S_OK; }
static HRESULT WINAPI installer_put_ParentWindow(installer *self, IUnknown *value) { return set_object((IDispatch **)&self->window, (IDispatch *)value); }
static HRESULT WINAPI installer_get_ParentWindow(installer *self, IUnknown **out) { return copy_object((IDispatch **)out, (IDispatch *)self->window); }
static HRESULT WINAPI installer_no(installer *self, VARIANT_BOOL *out) { return out ? (*out = VARIANT_FALSE, S_OK) : E_POINTER; }

static HRESULT WINAPI installer_Begin(installer *self, IUnknown *progress, IUnknown *callback, VARIANT state, IDispatch **out)
{
	return out ? (*out = NULL, ready(self->updates)) : E_POINTER;
}

static HRESULT WINAPI installer_End(installer *self, IDispatch *job, IDispatch **out) { return !job || !out ? E_POINTER : (*out = NULL, E_INVALIDARG); }
static HRESULT WINAPI installer_Install(installer *self, IDispatch **out) { return out ? (*out = NULL, ready(self->updates)) : E_POINTER; }
static HRESULT WINAPI installer_RunWizard(installer *self, BSTR title, IDispatch **out) { return out ? (*out = NULL, ready(self->updates)) : E_POINTER; }
static HRESULT WINAPI installer_Commit(installer *self, DWORD flags) { return S_OK; }

static const void *const installer_methods[] = {BASE, (void *)installer_get_ClientApplicationID, (void *)installer_put_ClientApplicationID,
	(void *)installer_get_IsForced, (void *)installer_put_IsForced, (void *)installer_get_ParentHwnd, (void *)installer_put_ParentHwnd,
	(void *)installer_put_ParentWindow, (void *)installer_get_ParentWindow, (void *)installer_get_Updates, (void *)installer_put_Updates,
	(void *)installer_Begin, (void *)installer_Begin, (void *)installer_End, (void *)installer_End, (void *)installer_Install, (void *)installer_RunWizard,
	(void *)installer_no, (void *)installer_Install, (void *)installer_get_AllowSourcePrompts, (void *)installer_put_AllowSourcePrompts, (void *)installer_no,
	(void *)installer_get_ForceQuiet, (void *)installer_put_ForceQuiet, (void *)installer_get_AttemptCloseAppsIfNecessary,
	(void *)installer_put_AttemptCloseAppsIfNecessary, (void *)installer_Commit};
static const thing_kind installer_kind = {{&IID_IUpdateInstaller, &IID_IUpdateInstaller2, &IID_IUpdateInstaller3, &IID_IUpdateInstaller4}, installer_members,
	ARRAYSIZE(installer_members), installer_end, .type = L"IUpdateInstaller4"};

HRESULT installer_new(BSTR client, IDispatch **out)
{
	installer *const made = thing_new(sizeof *made, installer_methods, &installer_kind);
	if (made) {
		made->prompts = VARIANT_TRUE;
		set_text(&made->client, client);
	}
	return give_new(made, out);
}

HRESULT installer_create(IDispatch **out) { return installer_new(NULL, out); }
