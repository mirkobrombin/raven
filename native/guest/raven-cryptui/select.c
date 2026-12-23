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

static BOOL show(HWND owner, const WCHAR *title, struct list *list)
{
	struct dialog_template template;
	INT_PTR answer;

	begin_dialog(&template, 5, 280, 170, title);
	put_control(&template, SS_LEFT | SS_NOPREFIX, 7, 7, 266, 18, PROMPT, DIALOG_STATIC, L"");
	put_control(&template, WS_BORDER | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | (list->several ? LBS_MULTIPLESEL : 0), 7, 28, 266, 113, LIST,
		DIALOG_LIST, L"");
	put_control(&template, BS_PUSHBUTTON | WS_TABSTOP, 7, 149, 70, 14, VIEW, DIALOG_BUTTON, L"&View Certificate");
	if (list->manage)
		put_control(&template, BS_PUSHBUTTON | WS_TABSTOP, 82, 149, 50, 14, REMOVE, DIALOG_BUTTON, L"&Remove");
	else
		put_control(&template, BS_DEFPUSHBUTTON | WS_TABSTOP, 168, 149, 50, 14, IDOK, DIALOG_BUTTON, L"OK");
	put_control(&template, BS_PUSHBUTTON | WS_TABSTOP, 223, 149, 50, 14, IDCANCEL, DIALOG_BUTTON, list->manage ? L"Close" : L"Cancel");
	answer = DialogBoxIndirectParamW(this_module, (const DLGTEMPLATE *)template.words, owner, procedure, (LPARAM)list);
	if (answer == -1)
		return FALSE;
	return answer == IDOK ? TRUE : fail(ERROR_CANCELLED);
}

static const WCHAR default_title[] = L"Select Certificate", default_prompt[] = L"Select the certificate you want to use.";

EXPORT PCCERT_CONTEXT WINAPI CryptUIDlgSelectCertificateFromStore(HCERTSTORE store, HWND owner, LPCWSTR title, LPCWSTR prompt, DWORD hidden_columns, DWORD flags,
	void *reserved)
{
	struct list list = {0};

	if (!store) {
		fail(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	list.prompt = prompt ? prompt : default_prompt;
	list.stores = &store;
	list.store_count = 1;
	show(owner, title ? title : default_title, &list);
	return list.chosen;
}

/* What both forms of the question come to: the certificate, or, for several, nothing and the store of the program filled. */
static const CERT_CONTEXT *select_certificate(const struct selection_w *asked, const WCHAR *title, const WCHAR *prompt)
{
	struct list list = {0};

	list.prompt = prompt ? prompt : default_prompt;
	list.stores = asked->shown;
	list.store_count = asked->shown_count;
	list.filter = asked->filter;
	list.display = asked->display;
	list.argument = asked->argument;
	if (asked->flags & SELECT_SEVERAL && asked->size >= sizeof *asked)
		list.several = asked->selected;
	show(asked->owner, title ? title : default_title, &list);
	return list.chosen;
}

static BOOL sound(const struct selection_w *asked)
{
	return asked && asked->size >= FIELD_OFFSET(struct selection_w, selected) && asked->shown_count && asked->shown ? TRUE : fail(ERROR_INVALID_PARAMETER);
}

EXPORT PCCERT_CONTEXT WINAPI CryptUIDlgSelectCertificateW(const struct selection_w *asked)
{
	return sound(asked) ? select_certificate(asked, asked->title, asked->prompt) : NULL;
}

EXPORT PCCERT_CONTEXT WINAPI CryptUIDlgSelectCertificateA(const struct selection_a *asked)
{
	const CERT_CONTEXT *chosen;
	WCHAR *title, *prompt;

	if (!sound((const struct selection_w *)asked))
		return NULL;
	title = widen(asked->title);
	prompt = widen(asked->prompt);
	chosen = select_certificate((const struct selection_w *)asked, title, prompt);
	release(title);
	release(prompt);
	return chosen;
}

/* The user's own certificates, those of other people and the authorities. */
EXPORT BOOL WINAPI CryptUIDlgCertMgr(PCCRYPTUI_CERT_MGR_STRUCT asked)
{
	static const WCHAR *const names[] = {L"MY", L"AddressBook", L"CA", L"TrustedPublisher"};
	HCERTSTORE stores[ARRAYSIZE(names)];
	struct list list = {0};
	const WCHAR *title;
	DWORD index;

	if (!asked || asked->dwSize != sizeof *asked)
		return fail(ERROR_INVALID_PARAMETER);
	title = asked->pwszTitle ? asked->pwszTitle : L"Certificates";
	for (index = 0; index < ARRAYSIZE(names); ++index)
		if ((stores[list.store_count] = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_CURRENT_USER, names[index])))
			++list.store_count;
	list.stores = stores;
	list.prompt = L"These are the certificates kept for you.";
	list.manage = TRUE;
	show(asked->hwndParent, title, &list);
	while (list.store_count)
		CertCloseStore(stores[--list.store_count], 0);
	return TRUE;
}
