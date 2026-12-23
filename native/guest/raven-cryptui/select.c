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
