/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: PrintDlgEx, a property sheet whose General page has the controls of the print dialog and which a program adds pages of
 * its own to. The lower part of the General page may be a dialog of the program's, which hears of what happens through a callback. */
#define COBJMACROS
#include "print.h"
#include <commctrl.h>
#include <prsht.h>
#include <ocidl.h>

static const IID callback_iid = {0x5852a2c3, 0x6530, 0x11d1, {0xb6, 0xa3, 0x00, 0x00, 0xf8, 0x75, 0x7b, 0xf9}};
static const IID services_iid = {0x509aaeda, 0x5639, 0x11d1, {0xb6, 0xa1, 0x00, 0x00, 0xf8, 0x75, 0x7b, 0xf9}};

typedef struct Sheet {
	/* The services a callback is given; they last as long as the dialog. */
	const void *services;
	Job job;
	PRINTDLGEXW *request;
	IPrintDialogCallback *callback;
	IObjectWithSite *sited;
	const DLGTEMPLATE *lower;
	HWND page;
	BOOL accepted, applied;
} Sheet;

/* ---- what a callback may ask ---- */

static HRESULT STDMETHODCALLTYPE services_query(void *self, REFIID iid, void **object)
{
	*object = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &services_iid) ? self : NULL;
	return *object ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE services_count(void *self) { return 1; }

static HRESULT STDMETHODCALLTYPE services_mode(Sheet *self, DEVMODEW *out, UINT *size)
{
	const DEVMODEW *mode = self->job.device.mode;
	const UINT needed = (UINT)mode->dmSize + mode->dmDriverExtra;
	if (!size)
		return E_INVALIDARG;
	const BOOL fits = out && *size >= needed;
	*size = needed;
	if (!fits)
		return out ? E_NOT_SUFFICIENT_BUFFER : S_OK;
	CopyMemory(out, mode, needed);
	return S_OK;
}

static HRESULT services_text(const WCHAR *text, WCHAR *out, UINT *size)
{
	const UINT needed = (UINT)lstrlenW(text) + 1;
	if (!size)
		return E_INVALIDARG;
	const BOOL fits = out && *size >= needed;
	*size = needed;
	if (!fits)
		return out ? E_NOT_SUFFICIENT_BUFFER : S_OK;
	lstrcpyW(out, text);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE services_printer(Sheet *self, WCHAR *out, UINT *size) { return services_text(self->job.device.printer, out, size); }
static HRESULT STDMETHODCALLTYPE services_port(Sheet *self, WCHAR *out, UINT *size) { return services_text(self->job.device.port, out, size); }

static const void *const services_table[] = {services_query, services_count, services_count, services_mode, services_printer, services_port};

/* ---- the General page ---- */

static BOOL told(Sheet *sheet, HWND window, UINT message, WPARAM wparam, LPARAM lparam, LRESULT *result)
{
	*result = 0;
	return sheet->callback && sheet->callback->lpVtbl->HandleMessage(sheet->callback, window, message, wparam, lparam, result) == S_OK;
}

static INT_PTR CALLBACK lower_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	LRESULT result;
	if (message == WM_INITDIALOG)
		SetPropW(window, L"RavenPrintSheet", (HANDLE)lparam);
	Sheet *sheet = GetPropW(window, L"RavenPrintSheet");
	if (!sheet)
		return FALSE;
	const BOOL done = told(sheet, window, message, wparam, message == WM_INITDIALOG ? (LPARAM)sheet->request : lparam, &result);
	if (message == WM_DESTROY)
		RemovePropW(window, L"RavenPrintSheet");
	if (done && message != WM_INITDIALOG)
		SetWindowLongPtrW(window, DWLP_MSGRESULT, result);
	return message == WM_INITDIALOG ? !done || result : done;
}
