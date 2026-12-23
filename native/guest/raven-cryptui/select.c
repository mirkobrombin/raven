/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The windows of cryptui.dll that let the user choose a certificate and look after the ones there are. */
#include "cryptui.h"
#include "../raven-dialogs/template.h"

#define DIALOG_LIST 0x83
#define PROMPT 101
#define LIST 102
#define VIEW 103
#define REMOVE 104

typedef BOOL (WINAPI *display_certificate)(PCCERT_CONTEXT certificate, HWND owner, void *argument);

/* The header has no structure for the question of a program with stores of its own; the two forms differ only in their texts. */
#define SELECTION(name, string, page) \
	struct name { \
		DWORD size; \
		HWND owner; \
		DWORD flags; \
		string title; \
		DWORD hidden_columns; \
		string prompt; \
		PFNCFILTERPROC filter; \
		display_certificate display; \
		void *argument; \
		DWORD shown_count; \
		HCERTSTORE *shown; \
		DWORD store_count; \
		HCERTSTORE *stores; \
		DWORD page_count; \
		page pages; \
		HCERTSTORE selected; \
	}

SELECTION(selection_w, LPCWSTR, LPCPROPSHEETPAGEW);
SELECTION(selection_a, LPCSTR, LPCPROPSHEETPAGEA);

#define SELECT_SEVERAL 1

struct list {
	const WCHAR *prompt;
	HCERTSTORE *stores;
	DWORD store_count;
	PFNCFILTERPROC filter;
	display_certificate display;
	void *argument;
	/* A window to look after certificates removes them and chooses none. */
	BOOL manage;
	/* Where the ones chosen go when there may be several. */
	HCERTSTORE several;
	const CERT_CONTEXT *chosen;
};

static void add_certificate(HWND box, const struct list *list, const CERT_CONTEXT *certificate)
{
	struct text line = {0};
	BOOL first = FALSE;
	LRESULT at;

	if (list->filter && !list->filter(certificate, &first, list->argument))
		return;
	add_name(&line, certificate, 0);
	add_text(&line, L"  (");
	add_name(&line, certificate, CERT_NAME_ISSUER_FLAG);
	add_text(&line, L", ");
	add_date(&line, &certificate->pCertInfo->NotAfter);
	add_text(&line, L")");
	at = line.data ? SendMessageW(box, LB_ADDSTRING, 0, (LPARAM)line.data) : -1;
	release(line.data);
	if (at < 0)
		return;
	SendMessageW(box, LB_SETITEMDATA, at, (LPARAM)CertDuplicateCertificateContext(certificate));
	if (first)
		SendMessageW(box, list->several ? LB_SETSEL : LB_SETCURSEL, list->several ? TRUE : at, at);
}

static const CERT_CONTEXT *item(HWND box, LRESULT at)
{
	const LRESULT data = at < 0 ? LB_ERR : SendMessageW(box, LB_GETITEMDATA, at, 0);

	return data == LB_ERR ? NULL : (const CERT_CONTEXT *)data;
}

static void fill(HWND window, const struct list *list)
{
	const HWND box = GetDlgItem(window, LIST);
	DWORD index;

	SetDlgItemTextW(window, PROMPT, list->prompt);
	for (index = 0; index < list->store_count; ++index) {
		const CERT_CONTEXT *certificate = NULL;

		while ((certificate = CertEnumCertificatesInStore(list->stores[index], certificate)))
			add_certificate(box, list, certificate);
	}
	if (!list->several && SendMessageW(box, LB_GETCURSEL, 0, 0) < 0)
		SendMessageW(box, LB_SETCURSEL, 0, 0);
}

static void empty(HWND window)
{
	const HWND box = GetDlgItem(window, LIST);
	const LRESULT count = SendMessageW(box, LB_GETCOUNT, 0, 0);
	LRESULT at;

	for (at = 0; at < count; ++at)
		CertFreeCertificateContext(item(box, at));
}

static LRESULT current(HWND box, const struct list *list) { return SendMessageW(box, list->several ? LB_GETCARETINDEX : LB_GETCURSEL, 0, 0); }

static void remove_current(HWND window, const struct list *list)
{
	const HWND box = GetDlgItem(window, LIST);
	const LRESULT at = current(box, list);
	const CERT_CONTEXT *const certificate = item(box, at);

	if (!certificate || MessageBoxW(window, L"Remove this certificate? What was encrypted for it can no longer be read.", L"Certificates",
		MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
		return;
	if (CertDeleteCertificateFromStore(CertDuplicateCertificateContext(certificate))) {
		SendMessageW(box, LB_DELETESTRING, at, 0);
		CertFreeCertificateContext(certificate);
	}
}

static BOOL choose(HWND window, struct list *list)
{
	const HWND box = GetDlgItem(window, LIST);
	const LRESULT count = SendMessageW(box, LB_GETCOUNT, 0, 0);
	const CERT_CONTEXT *certificate;
	LRESULT at;

	if (!list->several) {
		certificate = item(box, current(box, list));
		if (certificate)
			list->chosen = CertDuplicateCertificateContext(certificate);
		return certificate != NULL;
	}
	for (at = 0; at < count; ++at)
		if (SendMessageW(box, LB_GETSEL, at, 0) > 0)
			CertAddCertificateContextToStore(list->several, item(box, at), CERT_STORE_ADD_ALWAYS, NULL);
	return TRUE;
}

static INT_PTR CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	struct list *const list = (struct list *)GetWindowLongPtrW(window, DWLP_USER);
	const CERT_CONTEXT *certificate;

	if (message == WM_INITDIALOG) {
		SetWindowLongPtrW(window, DWLP_USER, lparam);
		fill(window, (const struct list *)lparam);
		return TRUE;
	}
	if (message == WM_DESTROY)
		empty(window);
	if (message != WM_COMMAND)
		return FALSE;
	switch (LOWORD(wparam)) {
	case VIEW:
		certificate = item(GetDlgItem(window, LIST), current(GetDlgItem(window, LIST), list));
		if (certificate && !(list->display && list->display(certificate, window, list->argument)))
			view_certificate(window, NULL, certificate, 0);
		return TRUE;
	case REMOVE:
		remove_current(window, list);
		return TRUE;
	case IDOK:
		if (list->manage || choose(window, list))
			EndDialog(window, IDOK);
		return TRUE;
	case IDCANCEL:
		EndDialog(window, IDCANCEL);
		return TRUE;
	}
	return FALSE;
}
