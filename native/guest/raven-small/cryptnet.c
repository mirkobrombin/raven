/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* cryptnet.dll: certificates, lists of revoked ones and other objects taken from the addresses that certificates name. */
#define CERT_REVOCATION_PARA_HAS_EXTRA_FIELDS
#include <windows.h>
#include <wincrypt.h>
#include <wininet.h>

#define EXPORT __declspec(dllexport)
#define CONNECT_TIME 15000
#define LARGEST 0x4000000
#define ADDRESSES 16

static void *grab(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
static void drop(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}
static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* ---- The bytes behind an address ---- */

typedef struct {
	BYTE *bytes;
	DWORD size, room;
} content;

static BOOL put(content *to, const void *bytes, DWORD size)
{
	if (to->size + size > to->room) {
		const DWORD room = 2 * (to->size + size) + 4096;
		BYTE *const grown = to->bytes ? HeapReAlloc(GetProcessHeap(), 0, to->bytes, room) : grab(room);
		if (!grown || room > LARGEST)
			return refuse(ERROR_NOT_ENOUGH_MEMORY);
		to->bytes = grown;
		to->room = room;
	}
	CopyMemory(to->bytes + to->size, bytes, size);
	to->size += size;
	return TRUE;
}

static BOOL starts(const WCHAR *text, const WCHAR *with)
{
	const int length = lstrlenW(with);
	return lstrlenW(text) >= length && CompareStringOrdinal(text, length, with, length, TRUE) == CSTR_EQUAL;
}

static BOOL read_file(const WCHAR *path, content *out)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	BYTE part[4096];
	DWORD got;
	BOOL read;
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	while ((read = ReadFile(file, part, sizeof part, &got, NULL)) && got && (read = put(out, part, got)))
		;
	CloseHandle(file);
	return read;
}

static BOOL read_address(const WCHAR *url, DWORD flags, DWORD timeout, content *out)
{
	const DWORD cache = (flags & CRYPT_CACHE_ONLY_RETRIEVAL ? INTERNET_FLAG_OFFLINE : 0) | (flags & CRYPT_WIRE_ONLY_RETRIEVAL ? INTERNET_FLAG_RELOAD : 0) |
		(flags & CRYPT_DONT_CACHE_RESULT ? INTERNET_FLAG_NO_CACHE_WRITE : 0);
	DWORD time = timeout ? timeout : CONNECT_TIME, status = 0, size = sizeof status, got;
	const HINTERNET session = InternetOpenW(L"Microsoft-CryptoAPI/10.0", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
	HINTERNET answer = NULL;
	BYTE part[4096];
	BOOL read = FALSE;
	if (session) {
		InternetSetOptionW(session, INTERNET_OPTION_CONNECT_TIMEOUT, &time, sizeof time);
		InternetSetOptionW(session, INTERNET_OPTION_RECEIVE_TIMEOUT, &time, sizeof time);
		answer = InternetOpenUrlW(session, url, NULL, 0, cache | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_AUTH, 0);
	}
	if (answer) {
		if (starts(url, L"http") && HttpQueryInfoW(answer, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &size, NULL) && status != HTTP_STATUS_OK)
			SetLastError(status == HTTP_STATUS_NOT_FOUND ? ERROR_FILE_NOT_FOUND : ERROR_INVALID_DATA);
		else
			while ((read = InternetReadFile(answer, part, sizeof part, &got)) && got && (read = put(out, part, got)))
				;
	}
	if (answer || session) {
		const DWORD error = GetLastError();
		if (answer)
			InternetCloseHandle(answer);
		InternetCloseHandle(session);
		SetLastError(error);
	}
	return read;
}

static BOOL fetch(const WCHAR *url, DWORD flags, DWORD timeout, content *out)
{
	WCHAR path[MAX_PATH];
	int at = 0;
	if (starts(url, L"file:")) {
		/* file:///C:/name and file://server/name. */
		const WCHAR *from = url + 5;
		const BOOL own = starts(from, L"///");
		for (from += own ? 3 : 0; *from && at < MAX_PATH - 1; ++from)
			path[at++] = *from == L'/' ? L'\\' : *from;
		path[at] = 0;
		return read_file(path, out);
	}
	if (starts(url, L"http:") || starts(url, L"https:") || starts(url, L"ftp:"))
		return read_address(url, flags, timeout, out);
	return refuse(starts(url, L"ldap:") ? ERROR_NOT_SUPPORTED : ERROR_PATH_NOT_FOUND);
}

/* ---- What the bytes are ---- */

/* A store from the bytes of a certificate, a list, a store or a signed message, whatever the program asked for, with one item or more. */
static HCERTSTORE store_of(const content *from, DWORD kinds)
{
	const CERT_BLOB blob = {from->size, from->bytes};
	HCERTSTORE store = NULL;
	return CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &blob, kinds, CERT_QUERY_FORMAT_FLAG_ALL, 0, NULL, NULL, NULL, &store, NULL, NULL) ? store : NULL;
}

static BOOL give_objects(content *from, LPVOID *out)
{
	CRYPT_BLOB_ARRAY *const array = CryptMemAlloc(sizeof *array + sizeof *array->rgBlob + from->size);
	if (!array)
		return refuse(ERROR_NOT_ENOUGH_MEMORY);
	array->cBlob = 1;
	array->rgBlob = (CRYPT_DATA_BLOB *)(array + 1);
	array->rgBlob->cbData = from->size;
	array->rgBlob->pbData = (BYTE *)(array->rgBlob + 1);
	CopyMemory(array->rgBlob->pbData, from->bytes, from->size);
	*out = array;
	return TRUE;
}

static BOOL give_context(content *from, WORD kind, DWORD flags, LPVOID *out)
{
	static const DWORD both = CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED | CERT_QUERY_CONTENT_FLAG_SERIALIZED_STORE;
	const DWORD kinds = kind == 1 ? CERT_QUERY_CONTENT_FLAG_CERT | CERT_QUERY_CONTENT_FLAG_SERIALIZED_CERT | both : kind == 2 ?
		CERT_QUERY_CONTENT_FLAG_CRL | CERT_QUERY_CONTENT_FLAG_SERIALIZED_CRL | both : kind == 3 ?
		CERT_QUERY_CONTENT_FLAG_CTL | CERT_QUERY_CONTENT_FLAG_SERIALIZED_CTL | both : kind == 4 ? both : CERT_QUERY_CONTENT_FLAG_ALL;
	const HCERTSTORE store = store_of(from, kinds);
	if (!store)
		return refuse(CRYPT_E_NO_MATCH);
	/* A store is what was asked for, when more than one may come or its kind is a store's. */
	if (kind >= 4 || (flags & CRYPT_RETRIEVE_MULTIPLE_OBJECTS)) {
		*out = store;
		return TRUE;
	}
	*out = kind == 1 ? (void *)CertEnumCertificatesInStore(store, NULL) : kind == 2 ? (void *)CertEnumCRLsInStore(store, NULL) :
		(void *)CertEnumCTLsInStore(store, NULL);
	CertCloseStore(store, 0);
	return *out ? TRUE : refuse(CRYPT_E_NO_MATCH);
}

EXPORT WINBOOL WINAPI CryptRetrieveObjectByUrlW(LPCWSTR url, LPCSTR kind, DWORD flags, DWORD timeout, LPVOID *out, HCRYPTASYNC later,
	PCRYPT_CREDENTIALS credentials, LPVOID verify, PCRYPT_RETRIEVE_AUX_INFO extra)
{
	content got = {0};
	BOOL done;
	DWORD error;
	if (!url || !out)
		return refuse(ERROR_INVALID_PARAMETER);
	*out = NULL;
	if ((ULONG_PTR)kind >> 16 || (ULONG_PTR)kind > 5 || (flags & CRYPT_ASYNC_RETRIEVAL))
		return refuse(E_NOTIMPL);
	if ((done = fetch(url, flags, timeout, &got))) {
		if (extra && extra->cbSize >= FIELD_OFFSET(CRYPT_RETRIEVE_AUX_INFO, pLastSyncTime) + sizeof extra->pLastSyncTime && extra->pLastSyncTime)
			GetSystemTimeAsFileTime(extra->pLastSyncTime);
		done = kind ? give_context(&got, LOWORD((ULONG_PTR)kind), flags, out) : give_objects(&got, out);
	}
	error = GetLastError();
	drop(got.bytes);
	SetLastError(error);
	return done;
}

EXPORT WINBOOL WINAPI CryptRetrieveObjectByUrlA(LPCSTR url, LPCSTR kind, DWORD flags, DWORD timeout, LPVOID *out, HCRYPTASYNC later,
	PCRYPT_CREDENTIALS credentials, LPVOID verify, PCRYPT_RETRIEVE_AUX_INFO extra)
{
	const int length = url ? MultiByteToWideChar(CP_ACP, 0, url, -1, NULL, 0) : 0;
	WCHAR *const wide = length ? grab(length * sizeof *wide) : NULL;
	BOOL done;
	if (!wide)
		return refuse(url ? ERROR_NOT_ENOUGH_MEMORY : ERROR_INVALID_PARAMETER);
	MultiByteToWideChar(CP_ACP, 0, url, -1, wide, length);
	done = CryptRetrieveObjectByUrlW(wide, kind, flags, timeout, out, later, credentials, verify, extra);
	drop(wide);
	return done;
}

EXPORT WINBOOL WINAPI CryptCancelAsyncRetrieval(HCRYPTASYNC later) { return refuse(E_NOTIMPL); }
EXPORT WINBOOL WINAPI CryptInstallCancelRetrieval(PFN_CRYPT_CANCEL_RETRIEVAL ask, const void *argument, DWORD flags, void *reserved) { return TRUE; }
EXPORT WINBOOL WINAPI CryptUninstallCancelRetrieval(DWORD flags, void *reserved) { return TRUE; }

/* ---- The addresses a certificate names ---- */

typedef struct {
	const BYTE *bytes;
	DWORD size;
} piece;

/* One element of DER: its tag, what it holds and what comes after it. */
static BOOL element(piece *from, BYTE *tag, piece *inside)
{
	DWORD at = 2, length;
	if (from->size < 2)
		return FALSE;
	*tag = from->bytes[0];
	if ((length = from->bytes[1]) & 0x80) {
		DWORD count = length & 0x7F;
		if (!count || count > 4 || from->size < 2 + count)
			return FALSE;
		for (length = 0; count--; ++at)
			length = length << 8 | from->bytes[at];
	}
	if (length > from->size - at)
		return FALSE;
	inside->bytes = from->bytes + at;
	inside->size = length;
	from->bytes += at + length;
	from->size -= at + length;
	return TRUE;
}

/* Names of the kind for addresses, at any depth. */
static DWORD find_addresses(piece from, piece *found, DWORD count, int depth)
{
	BYTE tag;
	piece inside;
	while (element(&from, &tag, &inside)) {
		if (tag == 0x86) {
			if (count < ADDRESSES)
				found[count++] = inside;
		} else if ((tag & 0x20) && depth < 6)
			count = find_addresses(inside, found, count, depth + 1);
	}
	return count;
}

/* Where the certificate of the issuer is: the addresses beside 1.3.6.1.5.5.7.48.2. */
static DWORD find_issuers(piece from, piece *found)
{
	static const BYTE issuers[] = {0x2B, 6, 1, 5, 5, 7, 0x30, 2};
	BYTE tag;
	piece list, one, method;
	DWORD count = 0;
	if (!element(&from, &tag, &list) || tag != 0x30)
		return 0;
	while (element(&list, &tag, &one)) {
		if (!element(&one, &tag, &method) || tag != 6 || method.size != sizeof issuers)
			continue;
		DWORD equal = 0;
		while (equal < sizeof issuers && method.bytes[equal] == issuers[equal])
			++equal;
		if (equal == sizeof issuers)
			count = find_addresses(one, found, count, 0);
	}
	return count;
}

EXPORT WINBOOL WINAPI CryptGetObjectUrl(LPCSTR kind, LPVOID object, DWORD flags, PCRYPT_URL_ARRAY urls, DWORD *size, PCRYPT_URL_INFO information,
	DWORD *information_size, LPVOID reserved)
{
	const BOOL issuer = kind == URL_OID_CERTIFICATE_ISSUER;
	const CERT_CONTEXT *const certificate = object;
	const CERT_EXTENSION *extension;
	piece all, found[ADDRESSES];
	DWORD count, needed, room;
	WCHAR *text;
	if ((ULONG_PTR)kind >> 16 || !size || !object)
		return refuse(ERROR_INVALID_PARAMETER);
	if (!issuer && kind != URL_OID_CERTIFICATE_CRL_DIST_POINT)
		return refuse(ERROR_FILE_NOT_FOUND);
	extension = CertFindExtension(issuer ? szOID_AUTHORITY_INFO_ACCESS : szOID_CRL_DIST_POINTS, certificate->pCertInfo->cExtension, certificate->pCertInfo->rgExtension);
	if (!extension)
		return refuse(CRYPT_E_NOT_FOUND);
	all.bytes = extension->Value.pbData;
	all.size = extension->Value.cbData;
	if (!(count = issuer ? find_issuers(all, found) : find_addresses(all, found, 0, 0)))
		return refuse(CRYPT_E_NOT_FOUND);
	needed = sizeof *urls + count * sizeof *urls->rgwszUrl;
	for (DWORD index = 0; index < count; ++index)
		needed += (found[index].size + 1) * sizeof(WCHAR);
	room = *size;
	*size = needed;
	if (information_size) {
		const DWORD whole = sizeof *information + sizeof(DWORD);
		const DWORD given = *information_size;
		*information_size = whole;
		if (information) {
			if (given < whole)
				return refuse(ERROR_MORE_DATA);
			information->cbSize = sizeof *information;
			information->dwSyncDeltaTime = 0;
			information->cGroup = 1;
			information->rgcGroupEntry = (DWORD *)(information + 1);
			*information->rgcGroupEntry = count;
		}
	}
	if (!urls)
		return TRUE;
	if (room < needed)
		return refuse(ERROR_MORE_DATA);
	urls->cUrl = count;
	urls->rgwszUrl = (LPWSTR *)(urls + 1);
	text = (WCHAR *)(urls->rgwszUrl + count);
	for (DWORD index = 0; index < count; ++index) {
		urls->rgwszUrl[index] = text;
		for (DWORD at = 0; at < found[index].size; ++at)
			*text++ = found[index].bytes[at];
		*text++ = 0;
	}
	return TRUE;
}

/* ---- Whether a certificate was revoked ---- */

static CRYPT_URL_ARRAY *lists_of(const CERT_CONTEXT *certificate)
{
	DWORD size = 0;
	CRYPT_URL_ARRAY *urls = NULL;
	if (!CryptGetObjectUrl(URL_OID_CERTIFICATE_CRL_DIST_POINT, (void *)certificate, 0, NULL, &size, NULL, NULL, NULL) || !(urls = grab(size)))
		return NULL;
	if (CryptGetObjectUrl(URL_OID_CERTIFICATE_CRL_DIST_POINT, (void *)certificate, 0, urls, &size, NULL, NULL, NULL))
		return urls;
	drop(urls);
	return NULL;
}

/* A list counts when the issuer signed it and it is still current. */
static BOOL counts(const CRL_CONTEXT *list, const CERT_CONTEXT *certificate, const CERT_CONTEXT *issuer)
{
	if (!CertCompareCertificateName(X509_ASN_ENCODING, &list->pCrlInfo->Issuer, &certificate->pCertInfo->Issuer) ||
		CertVerifyCRLTimeValidity(NULL, list->pCrlInfo) > 0)
		return FALSE;
	return !issuer || CryptVerifyCertificateSignatureEx(0, X509_ASN_ENCODING, CRYPT_VERIFY_CERT_SIGN_SUBJECT_CRL, (void *)list, CRYPT_VERIFY_CERT_SIGN_ISSUER_CERT,
		(void *)issuer, 0, NULL);
}

static DWORD check(const CERT_CONTEXT *certificate, const CERT_CONTEXT *issuer, DWORD flags, DWORD timeout, DWORD *reason)
{
	CRYPT_URL_ARRAY *const urls = lists_of(certificate);
	DWORD answer = urls ? CRYPT_E_REVOCATION_OFFLINE : CRYPT_E_NO_REVOCATION_CHECK;
	const DWORD how = flags & CERT_VERIFY_CACHE_ONLY_BASED_REVOCATION ? CRYPT_CACHE_ONLY_RETRIEVAL : 0;
	for (DWORD index = 0; urls && answer == (DWORD)CRYPT_E_REVOCATION_OFFLINE && index < urls->cUrl; ++index) {
		const CRL_CONTEXT *list;
		CRL_ENTRY *entry = NULL;
		if (!CryptRetrieveObjectByUrlW(urls->rgwszUrl[index], CONTEXT_OID_CRL, how, timeout, (void **)&list, NULL, NULL, NULL, NULL))
			continue;
		if (counts(list, certificate, issuer) && CertFindCertificateInCRL(certificate, list, 0, NULL, &entry))
			answer = entry ? CRYPT_E_REVOKED : ERROR_SUCCESS;
		if (entry) {
			const CERT_EXTENSION *const why = CertFindExtension(szOID_CRL_REASON_CODE, entry->cExtension, entry->rgExtension);
			/* An enumeration of one byte. */
			if (why && why->Value.cbData == 3 && why->Value.pbData[0] == 10)
				*reason = why->Value.pbData[2];
		}
		CertFreeCRLContext(list);
	}
	drop(urls);
	return answer;
}

EXPORT WINBOOL WINAPI CertDllVerifyRevocation(DWORD encoding, DWORD type, DWORD count, PVOID contexts[], DWORD flags, PCERT_REVOCATION_PARA parameters,
	PCERT_REVOCATION_STATUS status)
{
	DWORD error = ERROR_SUCCESS, index = 0, reason = 0;
	const DWORD timeout = parameters && parameters->cbSize >= FIELD_OFFSET(CERT_REVOCATION_PARA, dwUrlRetrievalTimeout) + sizeof(DWORD) ?
		parameters->dwUrlRetrievalTimeout : 0;
	if (type != CERT_CONTEXT_REVOCATION_TYPE)
		error = CRYPT_E_NO_REVOCATION_CHECK;
	else if (!count || !contexts)
		error = E_INVALIDARG;
	for (; !error && index < count; ++index) {
		const CERT_CONTEXT *const issuer = index + 1 < count ? contexts[index + 1] : parameters && parameters->cbSize > sizeof(DWORD) ? parameters->pIssuerCert : NULL;
		if ((error = check(contexts[index], issuer, flags, timeout, &reason)))
			break;
	}
	if (status && status->cbSize >= FIELD_OFFSET(CERT_REVOCATION_STATUS, dwReason) + sizeof status->dwReason) {
		status->dwIndex = error ? index : 0;
		status->dwError = error;
		status->dwReason = reason;
	}
	return error ? refuse(error) : TRUE;
}

EXPORT WINBOOL WINAPI CertDllVerifyCTLUsage(DWORD encoding, DWORD type, void *subject, PCTL_USAGE usage, DWORD flags, PCTL_VERIFY_USAGE_PARA parameters,
	PCTL_VERIFY_USAGE_STATUS status)
{
	return refuse(CRYPT_E_NO_VERIFY_USAGE_CHECK);
}

EXPORT WINBOOL WINAPI CryptGetTimeValidObject(LPCSTR kind, LPVOID object, PCCERT_CONTEXT issuer, LPFILETIME time, DWORD flags, DWORD timeout, LPVOID *out,
	PCRYPT_CREDENTIALS credentials, PCRYPT_GET_TIME_VALID_OBJECT_EXTRA_INFO extra)
{
	CRYPT_URL_ARRAY *urls;
	BOOL done = FALSE;
	if (kind != TIME_VALID_OID_GET_CRL_FROM_CERT || !object)
		return refuse(E_NOTIMPL);
	if (!(urls = lists_of(object)))
		return refuse(CRYPT_E_NOT_FOUND);
	for (DWORD index = 0; !done && index < urls->cUrl; ++index)
		done = CryptRetrieveObjectByUrlW(urls->rgwszUrl[index], CONTEXT_OID_CRL, flags, timeout, out, NULL, credentials, NULL, NULL);
	drop(urls);
	return done;
}

EXPORT WINBOOL WINAPI CryptFlushTimeValidObject(LPCSTR kind, LPVOID object, PCCERT_CONTEXT issuer, DWORD flags, LPVOID reserved) { return TRUE; }
EXPORT BOOL WINAPI I_CryptNetIsConnected(void)
{
	DWORD state;
	return InternetGetConnectedState(&state, 0);
}
EXPORT BOOL WINAPI I_CryptNetGetConnectivity(DWORD flags) { return I_CryptNetIsConnected(); }
EXPORT HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
EXPORT HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
