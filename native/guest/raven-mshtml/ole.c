/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the document as an object other programs embed. It is loaded through the interfaces of persistence, shown in place in a
 * window of the program, and takes its commands. */
#include "page.h"
#include <objsafe.h>
#include <docobj.h>

static document *of(const void *face) { return (document *)owner_of(face); }

#define COMMON(name) (void *)face_QueryInterface, (void *)face_AddRef, (void *)face_Release

/* ---- what the program offers ---- */

HRESULT site_service(document *page, REFGUID service, REFIID riid, void **out)
{
	IServiceProvider *services;
	HRESULT status = E_NOINTERFACE;
	*out = NULL;
	while (page->outer)
		page = page->outer;
	if (page->host_ui && SUCCEEDED(IDocHostUIHandler_QueryInterface(page->host_ui, &IID_IServiceProvider, (void **)&services))) {
		status = IServiceProvider_QueryService(services, service, riid, out);
		IServiceProvider_Release(services);
	}
	if (FAILED(status) && page->site && SUCCEEDED(IOleClientSite_QueryInterface(page->site, &IID_IServiceProvider, (void **)&services))) {
		status = IServiceProvider_QueryService(services, service, riid, out);
		IServiceProvider_Release(services);
	}
	if (SUCCEEDED(status) && !*out)
		status = E_NOINTERFACE;
	return status;
}

HRESULT give_external(VARIANT *out, document *page)
{
	IDispatch *made = NULL;
	while (page->outer)
		page = page->outer;
	if (page->host_ui && SUCCEEDED(IDocHostUIHandler_GetExternal(page->host_ui, &made)) && made) {
		out->vt = VT_DISPATCH;
		out->pdispVal = made;
		return S_OK;
	}
	return give_object(out, NULL);
}

void show_status(document *page, const WCHAR *text)
{
	while (page->outer)
		page = page->outer;
	if (page->place_frame)
		IOleInPlaceFrame_SetStatusText(page->place_frame, text ? text : L"");
}

static IOleCommandTarget *program_commands(document *page)
{
	IOleCommandTarget *target = NULL;
	if (page->site && FAILED(IOleClientSite_QueryInterface(page->site, &IID_IOleCommandTarget, (void **)&target)))
		target = NULL;
	return target;
}

static void tell_program(document *page, DWORD command, VARIANT *value)
{
	IOleCommandTarget *const target = page->outer ? NULL : program_commands(page);
	if (!target)
		return;
	IOleCommandTarget_Exec(target, NULL, command, OLECMDEXECOPT_DONTPROMPTUSER, value, NULL);
	IOleCommandTarget_Release(target);
}

void ole_navigated(document *page)
{
	VARIANT title;
	if (page->outer)
		return;
	if (SUCCEEDED(object_read(&page->base.base, MEMBER_title, &title))) {
		if (page->view->dialog && *title.bstrVal)
			SetWindowTextW(page->view->dialog, title.bstrVal);
		tell_program(page, OLECMDID_SETTITLE, &title);
		VariantClear(&title);
	}
}

void ole_ready(document *page)
{
	VARIANT value;
	if (page->outer)
		return;
	give_number(&value, 0);
	tell_program(page, OLECMDID_SETPROGRESSPOS, &value);
	tell_program(page, OLECMDID_HTTPEQUIV_DONE, NULL);
	if (page->advise)
		IOleAdviseHolder_SendOnRename(page->advise, page->moniker);
}
