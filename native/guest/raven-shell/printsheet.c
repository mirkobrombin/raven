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

/* The program's dialog takes the place of the pages and the copies. */
static void put_lower(HWND window, Sheet *sheet)
{
	static const int replaced[] = {grp1, rad1, rad2, rad3, rad4, edt1, grp2, stc5, edt3, chx2};
	RECT place;
	for (int index = 0; index < ARRAYSIZE(replaced); ++index)
		DestroyWindow(GetDlgItem(window, replaced[index]));
	GetWindowRect(GetDlgItem(window, grp4), &place);
	MapWindowPoints(NULL, window, (POINT *)&place, 2);
	const HWND lower = CreateDialogIndirectParamW(GetModuleHandleW(NULL), sheet->lower, window, lower_proc, (LPARAM)sheet);
	if (lower)
		SetWindowPos(lower, NULL, 0, place.bottom, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_SHOWWINDOW);
}

static void start(HWND window, Sheet *sheet)
{
	const HWND frame = GetParent(window);
	LRESULT result;
	sheet->page = window;
	/* A program without a dialog of its own hears of the page before anything is in it, and has the services once it is filled. */
	if (!sheet->lower)
		told(sheet, window, WM_INITDIALOG, 0, (LPARAM)sheet->request, &result);
	job_show(window, &sheet->job);
	if (sheet->lower)
		put_lower(window, sheet);
	SetDlgItemTextW(frame, IDOK, L"&Print");
	SendMessageW(frame, PSM_CHANGED, (WPARAM)window, 0);
	if (sheet->sited)
		IObjectWithSite_SetSite(sheet->sited, (IUnknown *)sheet);
	if (sheet->callback) {
		sheet->callback->lpVtbl->SelectionChange(sheet->callback);
		sheet->callback->lpVtbl->InitDone(sheet->callback);
	}
}

static BOOL notified(HWND window, Sheet *sheet, const PSHNOTIFY *what)
{
	switch (what->hdr.code) {
	case PSN_KILLACTIVE:
		SetWindowLongPtrW(window, DWLP_MSGRESULT, sheet->lower || job_take(window, &sheet->job) ? FALSE : TRUE);
		return TRUE;
	case PSN_APPLY:
		/* Apply keeps the choice and the dialog; the print button keeps it and ends it. */
		*(what->lParam ? &sheet->accepted : &sheet->applied) = TRUE;
		SetWindowLongPtrW(window, DWLP_MSGRESULT, PSNRET_NOERROR);
		return TRUE;
	}
	return FALSE;
}

static INT_PTR CALLBACK general_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	Sheet *sheet = GetPropW(window, L"RavenPrintSheet");
	LRESULT result;
	BOOL changed;
	if (message == WM_INITDIALOG) {
		sheet = (Sheet *)((const PROPSHEETPAGEW *)lparam)->lParam;
		SetPropW(window, L"RavenPrintSheet", sheet);
		start(window, sheet);
		return TRUE;
	}
	if (!sheet)
		return FALSE;
	if (!sheet->lower && told(sheet, window, message, wparam, lparam, &result)) {
		SetWindowLongPtrW(window, DWLP_MSGRESULT, result);
		return TRUE;
	}
	if (message == WM_DESTROY)
		RemovePropW(window, L"RavenPrintSheet");
	if (message == WM_NOTIFY)
		return notified(window, sheet, (const PSHNOTIFY *)lparam);
	if (message != WM_COMMAND || !job_command(window, &sheet->job, wparam, &changed))
		return FALSE;
	if (changed && sheet->callback)
		sheet->callback->lpVtbl->SelectionChange(sheet->callback);
	return TRUE;
}

/* ---- the sheet ---- */

static void lay_out(Template *made)
{
	DLGTEMPLATE *frame = (DLGTEMPLATE *)made->words;
	template_begin(made, L"General", 288, 160);
	frame->style = DS_SETFONT | DS_3DLOOK | DS_CONTROL | WS_CHILD | WS_CAPTION | WS_DISABLED;
	job_layout(made, TRUE);
}
