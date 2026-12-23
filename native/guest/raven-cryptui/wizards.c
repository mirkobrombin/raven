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

EXPORT BOOL WINAPI CryptUIWizImport(DWORD flags, HWND owner, LPCWSTR title, PCCRYPTUI_WIZ_IMPORT_SRC_INFO from, HCERTSTORE to)
{
	const BOOL silent = (flags & CRYPTUI_WIZ_NO_UI) != 0;
	const WCHAR *const caption = title ? title : L"Certificate Import Wizard";
	WCHAR path[MAX_PATH] = L"";
	HCERTSTORE store;
	BOOL done;

	if ((from && from->dwSize != sizeof *from) || (!from && silent))
		return fail(ERROR_INVALID_PARAMETER);
	if (!from && !ask_file(owner, caption, path, ARRAYSIZE(path), FALSE))
		return FALSE;
	if (!silent && from && !ask(owner, caption, L"Do you want to install these certificates?"))
		return FALSE;
	switch (from ? from->dwSubjectChoice : CRYPTUI_WIZ_IMPORT_SUBJECT_FILE) {
	case CRYPTUI_WIZ_IMPORT_SUBJECT_FILE:
		store = open_file(from ? from->pwszFileName : path, from ? from->pwszPassword : NULL, flags);
		if (!store)
			return FALSE;
		done = import_store(owner, store, to, flags);
		CertCloseStore(store, 0);
		break;
	case CRYPTUI_WIZ_IMPORT_SUBJECT_CERT_CONTEXT:
		done = lets_in(flags, CRYPTUI_WIZ_IMPORT_ALLOW_CERT) ? import_certificate(owner, from->pCertContext, to, flags) : fail(E_INVALIDARG);
		break;
	case CRYPTUI_WIZ_IMPORT_SUBJECT_CRL_CONTEXT:
		done = lets_in(flags, CRYPTUI_WIZ_IMPORT_ALLOW_CRL) ? import_list(from->pCRLContext, to, flags) : fail(E_INVALIDARG);
		break;
	case CRYPTUI_WIZ_IMPORT_SUBJECT_CERT_STORE:
		done = import_store(owner, from->hCertStore, to, flags);
		break;
	case CRYPTUI_WIZ_IMPORT_SUBJECT_CTL_CONTEXT:
		return fail(ERROR_NOT_SUPPORTED);
	default:
		return fail(ERROR_INVALID_PARAMETER);
	}
	if (!silent)
		MessageBoxW(owner, done ? L"The import was successful." : L"The certificates could not be installed.", caption, done ? MB_OK : MB_OK | MB_ICONERROR);
	return done;
}

/* ---- export ---- */

static BOOL write_file(const WCHAR *path, const void *data, DWORD size)
{
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	DWORD written;
	BOOL done;

	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	done = WriteFile(file, data, size, &written, NULL) && written == size;
	CloseHandle(file);
	return done;
}

static BOOL write_base64(const WCHAR *path, const BYTE *data, DWORD size)
{
	DWORD length = 0;
	BOOL done = FALSE;
	char *text;

	if (!CryptBinaryToStringA(data, size, CRYPT_STRING_BASE64HEADER, NULL, &length) || !(text = allocate(length)))
		return FALSE;
	if (CryptBinaryToStringA(data, size, CRYPT_STRING_BASE64HEADER, text, &length))
		done = write_file(path, text, length);
	release(text);
	return done;
}

static BOOL write_pfx(const WCHAR *path, HCERTSTORE store, const CRYPTUI_WIZ_EXPORT_CERTCONTEXT_INFO *how)
{
	const DWORD flags = how->fExportPrivateKeys ? EXPORT_PRIVATE_KEYS | REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY : 0;
	const WCHAR *const password = how->pwszPassword ? how->pwszPassword : L"";
	CRYPT_DATA_BLOB blob = {0, NULL};
	BOOL done;

	if (!PFXExportCertStoreEx(store, &blob, password, NULL, flags) || !(blob.pbData = allocate(blob.cbData)))
		return FALSE;
	done = PFXExportCertStoreEx(store, &blob, password, NULL, flags) && write_file(path, blob.pbData, blob.cbData);
	release(blob.pbData);
	return done;
}

/* The certificate and, when wanted, the ones it leads to, in a store of their own. */
static HCERTSTORE gather(const CERT_CONTEXT *certificate, BOOL with_chain)
{
	const HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
	CERT_CHAIN_PARA wanted = {0};
	const CERT_CHAIN_CONTEXT *chain;
	DWORD index;

	if (!store)
		return NULL;
	CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_ALWAYS, NULL);
	wanted.cbSize = sizeof wanted;
	if (!with_chain || !CertGetCertificateChain(NULL, certificate, NULL, certificate->hCertStore, &wanted, 0, NULL, &chain))
		return store;
	for (index = 1; chain->cChain && index < chain->rgpChain[0]->cElement; ++index)
		CertAddCertificateContextToStore(store, chain->rgpChain[0]->rgpElement[index]->pCertContext, CERT_STORE_ADD_USE_EXISTING, NULL);
	CertFreeCertificateChain(chain);
	return store;
}

static BOOL export_store(const WCHAR *path, HCERTSTORE store, DWORD format, const CRYPTUI_WIZ_EXPORT_CERTCONTEXT_INFO *how)
{
	switch (format) {
	case CRYPTUI_WIZ_EXPORT_FORMAT_PFX:
		return how ? write_pfx(path, store, how) : fail(ERROR_INVALID_PARAMETER);
	case CRYPTUI_WIZ_EXPORT_FORMAT_PKCS7:
		return CertSaveStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, CERT_STORE_SAVE_AS_PKCS7, CERT_STORE_SAVE_TO_FILENAME_W, (void *)path, 0);
	case CRYPTUI_WIZ_EXPORT_FORMAT_SERIALIZED_CERT_STORE:
		return CertSaveStore(store, 0, CERT_STORE_SAVE_AS_STORE, CERT_STORE_SAVE_TO_FILENAME_W, (void *)path, 0);
	}
	return fail(ERROR_INVALID_PARAMETER);
}

static BOOL export_certificate(const WCHAR *path, const CERT_CONTEXT *certificate, const CRYPTUI_WIZ_EXPORT_CERTCONTEXT_INFO *how)
{
	const DWORD format = how ? how->dwExportFormat : CRYPTUI_WIZ_EXPORT_FORMAT_DER;
	HCERTSTORE store;
	BOOL done;

	if (how && how->dwSize != sizeof *how)
		return fail(ERROR_INVALID_PARAMETER);
	if (format == CRYPTUI_WIZ_EXPORT_FORMAT_DER)
		return write_file(path, certificate->pbCertEncoded, certificate->cbCertEncoded);
	if (format == CRYPTUI_WIZ_EXPORT_FORMAT_BASE64)
		return write_base64(path, certificate->pbCertEncoded, certificate->cbCertEncoded);
	store = gather(certificate, how->fExportChain);
	if (!store)
		return FALSE;
	done = export_store(path, store, format, how);
	CertCloseStore(store, 0);
	return done;
}

EXPORT BOOL WINAPI CryptUIWizExport(DWORD flags, HWND owner, LPCWSTR title, PCCRYPTUI_WIZ_EXPORT_INFO what, void *how)
{
	const BOOL silent = (flags & CRYPTUI_WIZ_NO_UI) != 0;
	const WCHAR *const caption = title ? title : L"Certificate Export Wizard";
	WCHAR typed[MAX_PATH] = L"";
	const WCHAR *path = typed;
	BOOL done;

	if (!what || what->dwSize != sizeof *what || !what->pCertContext || (silent && !what->pwszExportFileName))
		return fail(ERROR_INVALID_PARAMETER);
	if (silent) {
		path = what->pwszExportFileName;
	} else {
		if (what->pwszExportFileName && lstrlenW(what->pwszExportFileName) < (int)ARRAYSIZE(typed))
			lstrcpyW(typed, what->pwszExportFileName);
		if (!ask_file(owner, caption, typed, ARRAYSIZE(typed), TRUE))
			return FALSE;
	}
	switch (what->dwSubjectChoice) {
	case CRYPTUI_WIZ_EXPORT_CERT_CONTEXT:
		done = export_certificate(path, what->pCertContext, how);
		break;
	case CRYPTUI_WIZ_EXPORT_CRL_CONTEXT:
		done = write_file(path, what->pCRLContext->pbCrlEncoded, what->pCRLContext->cbCrlEncoded);
		break;
	case CRYPTUI_WIZ_EXPORT_CERT_STORE:
		done = export_store(path, what->hCertStore, CRYPTUI_WIZ_EXPORT_FORMAT_SERIALIZED_CERT_STORE, NULL);
		break;
	case CRYPTUI_WIZ_EXPORT_CERT_STORE_CERTIFICATES_ONLY:
		done = export_store(path, what->hCertStore, CRYPTUI_WIZ_EXPORT_FORMAT_PKCS7, NULL);
		break;
	default:
		return fail(ERROR_INVALID_PARAMETER);
	}
	if (!silent)
		MessageBoxW(owner, done ? L"The export was successful." : L"The certificates could not be saved.", caption, done ? MB_OK : MB_OK | MB_ICONERROR);
	return done;
}

/* ---- signing files ---- */

/* The runtime reads the signatures of files and writes none. */
EXPORT BOOL WINAPI CryptUIWizDigitalSign(DWORD flags, HWND owner, LPCWSTR title, PCCRYPTUI_WIZ_DIGITAL_SIGN_INFO what, PCCRYPTUI_WIZ_DIGITAL_SIGN_CONTEXT *out)
{
	if (out)
		*out = NULL;
	return fail(what ? ERROR_NOT_SUPPORTED : ERROR_INVALID_PARAMETER);
}

EXPORT BOOL WINAPI CryptUIWizFreeDigitalSignContext(PCCRYPTUI_WIZ_DIGITAL_SIGN_CONTEXT context) { return context ? fail(ERROR_INVALID_PARAMETER) : TRUE; }
