/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The wizards of cryptui.dll: certificates from a file into a store, and from a store into a file. */
#include "cryptui.h"
#include <commdlg.h>

static BOOL ask(HWND owner, const WCHAR *title, const WCHAR *question)
{
	return MessageBoxW(owner, question, title, MB_YESNO | MB_ICONQUESTION) == IDYES ? TRUE : fail(ERROR_CANCELLED);
}

static BOOL ask_file(HWND owner, const WCHAR *title, WCHAR *path, DWORD room, BOOL save)
{
	OPENFILENAMEW wanted = {0};

	wanted.lStructSize = sizeof wanted;
	wanted.hwndOwner = owner;
	wanted.lpstrTitle = title;
	wanted.lpstrFile = path;
	wanted.nMaxFile = room;
	wanted.lpstrFilter = L"Certificates\0*.cer;*.crt;*.der;*.pem;*.p7b;*.p7c;*.spc;*.pfx;*.p12;*.sst;*.crl\0All files\0*.*\0";
	wanted.Flags = OFN_EXPLORER | OFN_HIDEREADONLY | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
	return (save ? GetSaveFileNameW(&wanted) : GetOpenFileNameW(&wanted)) ? TRUE : fail(ERROR_CANCELLED);
}

/* ---- import ---- */

/* Where a certificate belongs that the program names no store for: one with its key is the user's own, one of an authority is with those. */
static const WCHAR *store_for(const CERT_CONTEXT *certificate)
{
	CERT_INFO *const info = certificate->pCertInfo;
	const CERT_EXTENSION *const extension = CertFindExtension(szOID_BASIC_CONSTRAINTS2, info->cExtension, info->rgExtension);
	CERT_BASIC_CONSTRAINTS2_INFO constraints = {0};
	DWORD size = 0;

	if (CertGetCertificateContextProperty(certificate, CERT_KEY_PROV_INFO_PROP_ID, NULL, &size))
		return L"MY";
	size = sizeof constraints;
	if (!extension || !CryptDecodeObject(X509_ASN_ENCODING, X509_BASIC_CONSTRAINTS2, extension->Value.pbData, extension->Value.cbData, 0, &constraints, &size) ||
		!constraints.fCA)
		return L"AddressBook";
	return CertCompareCertificateName(X509_ASN_ENCODING, &info->Issuer, &info->Subject) ? L"Root" : L"CA";
}

static HCERTSTORE open_place(const WCHAR *name, DWORD flags)
{
	return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, flags & CRYPTUI_WIZ_IMPORT_TO_LOCALMACHINE ? CERT_SYSTEM_STORE_LOCAL_MACHINE :
		CERT_SYSTEM_STORE_CURRENT_USER, name);
}

/* What the authority signs is believed from then on, so the user is asked even by a wizard without windows. */
static BOOL may_trust(HWND owner, const CERT_CONTEXT *certificate)
{
	struct text question = {0};
	int answer;

	add_text(&question, L"You are about to trust an authority that says it is:\n\n");
	add_name(&question, certificate, 0);
	add_text(&question, L"\n\nEvery site and program it vouches for will be trusted. Do you want to install this certificate?");
	answer = question.data ? MessageBoxW(owner, question.data, L"Security Warning", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) : IDNO;
	release(question.data);
	return answer == IDYES ? TRUE : fail(ERROR_CANCELLED);
}

static BOOL import_certificate(HWND owner, const CERT_CONTEXT *certificate, HCERTSTORE to, DWORD flags)
{
	const WCHAR *name;
	HCERTSTORE store;
	BOOL done;

	if (to)
		return CertAddCertificateContextToStore(to, certificate, CERT_STORE_ADD_REPLACE_EXISTING, NULL);
	name = store_for(certificate);
	if (!lstrcmpW(name, L"Root") && !may_trust(owner, certificate))
		return FALSE;
	store = open_place(name, flags);
	if (!store)
		return FALSE;
	done = CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_REPLACE_EXISTING, NULL);
	CertCloseStore(store, 0);
	return done;
}

static BOOL import_list(const CRL_CONTEXT *list, HCERTSTORE to, DWORD flags)
{
	HCERTSTORE store;
	BOOL done;

	if (to)
		return CertAddCRLContextToStore(to, list, CERT_STORE_ADD_REPLACE_EXISTING, NULL);
	store = open_place(L"CA", flags);
	if (!store)
		return FALSE;
	done = CertAddCRLContextToStore(store, list, CERT_STORE_ADD_REPLACE_EXISTING, NULL);
	CertCloseStore(store, 0);
	return done;
}

/* A program may say which kinds it lets in; without a word all come in. */
static BOOL lets_in(DWORD flags, DWORD kind)
{
	const DWORD kinds = CRYPTUI_WIZ_IMPORT_ALLOW_CERT | CRYPTUI_WIZ_IMPORT_ALLOW_CRL | CRYPTUI_WIZ_IMPORT_ALLOW_CTL;

	return !(flags & kinds) || flags & kind;
}

static BOOL import_store(HWND owner, HCERTSTORE from, HCERTSTORE to, DWORD flags)
{
	const CERT_CONTEXT *certificate = NULL;
	const CRL_CONTEXT *list = NULL;

	while (lets_in(flags, CRYPTUI_WIZ_IMPORT_ALLOW_CERT) && (certificate = CertEnumCertificatesInStore(from, certificate)))
		if (!import_certificate(owner, certificate, to, flags)) {
			CertFreeCertificateContext(certificate);
			return FALSE;
		}
	while (lets_in(flags, CRYPTUI_WIZ_IMPORT_ALLOW_CRL) && (list = CertEnumCRLsInStore(from, list)))
		if (!import_list(list, to, flags)) {
			CertFreeCRLContext(list);
			return FALSE;
		}
	return TRUE;
}

static BYTE *read_file(const WCHAR *path, DWORD *size)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	BYTE *data;

	if (file == INVALID_HANDLE_VALUE)
		return NULL;
	*size = GetFileSize(file, NULL);
	data = *size < 0x1000000 ? allocate(*size + 1) : NULL;
	if (data && !ReadFile(file, data, *size, size, NULL)) {
		release(data);
		data = NULL;
	}
	CloseHandle(file);
	return data;
}

/* The certificates of a file, whatever it holds them in; one with keys opens with its password. */
static HCERTSTORE open_file(const WCHAR *path, const WCHAR *password, DWORD flags)
{
	CRYPT_DATA_BLOB blob;
	HCERTSTORE store = NULL;

	blob.pbData = read_file(path, &blob.cbData);
	if (!blob.pbData)
		return NULL;
	if (PFXIsPFXBlob(&blob)) {
		const DWORD place = flags & CRYPTUI_WIZ_IMPORT_TO_LOCALMACHINE ? CRYPT_MACHINE_KEYSET : CRYPT_USER_KEYSET;

		store = PFXImportCertStore(&blob, password ? password : L"", place | CRYPT_EXPORTABLE);
	} else if (!CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &blob, CERT_QUERY_CONTENT_FLAG_CERT | CERT_QUERY_CONTENT_FLAG_CRL | CERT_QUERY_CONTENT_FLAG_SERIALIZED_STORE |
		CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED, CERT_QUERY_FORMAT_FLAG_ALL, 0, NULL, NULL, NULL, &store, NULL, NULL)) {
		store = NULL;
	}
	release(blob.pbData);
	return store;
}
