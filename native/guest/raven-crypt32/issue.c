/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

typedef BOOL(WINAPI *is_key_function)(NCRYPT_KEY_HANDLE);

/* A handle a program gives for a key is a provider's or the key storage's, and only the storage knows its own. */
static struct private_key given_key(ULONG_PTR handle, DWORD use)
{
	const is_key_function is_key = use == CERT_NCRYPT_KEY_SPEC ? NULL : (is_key_function)storage_function("NCryptIsKeyHandle");
	return (struct private_key){handle, is_key && is_key(handle) ? CERT_NCRYPT_KEY_SPEC : use};
}

static BOOL sign_bytes(const struct private_key *key, struct span bytes, const CRYPT_ALGORITHM_IDENTIFIER *algorithm, struct buffer *signature)
{
	const LPCWSTR hash = hash_name(algorithm->pszObjId);
	BYTE digest[LARGEST_HASH];
	const DWORD size = hash_bytes(hash, &bytes, 1, digest);

	return size && sign_digest(key, algorithm, hash, digest, size, signature);
}

/* A signed certificate, request or list: SEQUENCE { what is signed, signatureAlgorithm, signature BIT STRING }. */
static BOOL put_signed(struct buffer *out, struct span body, const CRYPT_ALGORITHM_IDENTIFIER *algorithm, const struct buffer *signature)
{
	static const BYTE unused;
	const DWORD whole = der_open(out, DER_SEQUENCE);
	DWORD bits;

	buffer_put(out, body.data, body.size);
	der_put_algorithm(out, algorithm);
	bits = der_open(out, DER_BITS);
	buffer_put(out, &unused, 1);
	buffer_put(out, signature->data, signature->size);
	der_close(out, bits);
	der_close(out, whole);
	return !out->failed;
}

BOOL WINAPI CryptSignCertificate(HCRYPTPROV_OR_NCRYPT_KEY_HANDLE handle, DWORD use, DWORD encoding, const BYTE *data, DWORD size,
	PCRYPT_ALGORITHM_IDENTIFIER algorithm, const void *reserved, BYTE *out, DWORD *out_size)
{
	const struct private_key key = given_key(handle, use);
	struct buffer signature = {0};
	const BOOL done = sign_bytes(&key, (struct span){data, size}, algorithm, &signature) && give_bytes(out, out_size, signature.data, signature.size);

	buffer_free(&signature);
	return done;
}

BOOL WINAPI CryptSignAndEncodeCertificate(HCRYPTPROV_OR_NCRYPT_KEY_HANDLE handle, DWORD use, DWORD encoding, LPCSTR kind, const void *structure,
	PCRYPT_ALGORITHM_IDENTIFIER algorithm, const void *reserved, BYTE *out, DWORD *out_size)
{
	const struct private_key key = given_key(handle, use);
	struct buffer signature = {0}, whole = {0};
	BYTE *body = NULL;
	DWORD size = 0;
	BOOL done;

	done = CryptEncodeObjectEx(encoding, kind, structure, 0, NULL, NULL, &size) && (body = crypt_allocate(size)) &&
		CryptEncodeObjectEx(encoding, kind, structure, 0, NULL, body, &size) && sign_bytes(&key, (struct span){body, size}, algorithm, &signature) &&
		put_signed(&whole, (struct span){body, size}, algorithm, &signature) && give_bytes(out, out_size, whole.data, whole.size);
	crypt_free(body);
	buffer_free(&signature);
	buffer_free(&whole);
	return done;
}

BOOL WINAPI CryptExportPublicKeyInfoEx(HCRYPTPROV_OR_NCRYPT_KEY_HANDLE handle, DWORD use, DWORD encoding, LPSTR oid, DWORD flags, void *auxiliary,
	PCERT_PUBLIC_KEY_INFO info, DWORD *size)
{
	const struct private_key key = given_key(handle, use);
	struct buffer encoded = {0};
	const BOOL done = export_public_key(&key, &encoded) &&
		CryptDecodeObjectEx(X509_ASN_ENCODING, X509_PUBLIC_KEY_INFO, encoded.data, encoded.size, 0, NULL, info, size);

	buffer_free(&encoded);
	return done;
}

BOOL WINAPI CryptExportPublicKeyInfo(HCRYPTPROV_OR_NCRYPT_KEY_HANDLE handle, DWORD use, DWORD encoding, PCERT_PUBLIC_KEY_INFO info, DWORD *size)
{
	return CryptExportPublicKeyInfoEx(handle, use, encoding, NULL, 0, NULL, info, size);
}

/* The name of a container nobody has yet, written as Windows writes an identifier. */
static void new_container(WCHAR *name)
{
	static const char digits[] = "0123456789abcdef";
	BYTE id[16];
	DWORD at;

	BCryptGenRandom(NULL, id, sizeof id, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	for (at = 0; at < sizeof id; ++at) {
		if (at == 4 || at == 6 || at == 8 || at == 10)
			*name++ = '-';
		*name++ = digits[id[at] >> 4];
		*name++ = digits[id[at] & 15];
	}
	*name = 0;
}

/* The key a certificate is made for when the program names it, or nothing at all, in place of a handle: it is made if it is not there. */
static BOOL find_or_make_key(CRYPT_KEY_PROV_INFO *info, struct private_key *key)
{
	HCRYPTPROV provider;
	HCRYPTKEY pair;

	if (!CryptAcquireContextW(&provider, info->pwszContainerName, info->pwszProvName, info->dwProvType, info->dwFlags) &&
		!CryptAcquireContextW(&provider, info->pwszContainerName, info->pwszProvName, info->dwProvType, info->dwFlags | CRYPT_NEWKEYSET))
		return FALSE;
	if (!CryptGetUserKey(provider, info->dwKeySpec, &pair) && !CryptGenKey(provider, info->dwKeySpec, 0, &pair)) {
		CryptReleaseContext(provider, 0);
		return FALSE;
	}
	CryptDestroyKey(pair);
	*key = (struct private_key){provider, info->dwKeySpec};
	return TRUE;
}

/* Time ::= UTCTime for the years 1950 to 2049, GeneralizedTime for the others. */
static void put_time(struct buffer *to, const SYSTEMTIME *time)
{
	const BOOL shorter = time->wYear >= 1950 && time->wYear < 2050;
	char text[24], *end;

	end = shorter ? put_decimal(text, time->wYear % 100, 2) : put_decimal(text, time->wYear, 4);
	end = put_decimal(put_decimal(end, time->wMonth, 2), time->wDay, 2);
	end = put_decimal(put_decimal(put_decimal(end, time->wHour, 2), time->wMinute, 2), time->wSecond, 2);
	*end++ = 'Z';
	der_put(to, shorter ? 0x17 : 0x18, text, (DWORD)(end - text));
}

static void put_extensions(struct buffer *to, const CERT_EXTENSIONS *extensions)
{
	static const BYTE yes = 0xff;
	const DWORD wrapped = der_open(to, 0xa3), list = der_open(to, DER_SEQUENCE);
	DWORD at, start;

	for (at = 0; at < extensions->cExtension; ++at) {
		start = der_open(to, DER_SEQUENCE);
		der_put_oid(to, extensions->rgExtension[at].pszObjId);
		if (extensions->rgExtension[at].fCritical)
			der_put(to, 0x01, &yes, 1);
		der_put(to, DER_OCTETS, extensions->rgExtension[at].Value.pbData, extensions->rgExtension[at].Value.cbData);
		der_close(to, start);
	}
	der_close(to, list);
	der_close(to, wrapped);
}

/* TBSCertificate ::= SEQUENCE { [0] version, serialNumber, signature, issuer, validity, subject, subjectPublicKeyInfo, [3] extensions } */
static BOOL put_certificate(struct buffer *to, const CERT_NAME_BLOB *name, const CRYPT_ALGORITHM_IDENTIFIER *algorithm, const SYSTEMTIME *from,
	const SYSTEMTIME *until, const struct buffer *public_key, const CERT_EXTENSIONS *extensions)
{
	const DWORD whole = der_open(to, DER_SEQUENCE);
	BYTE serial[16];
	DWORD start;

	/* A positive number that does not start with a zero byte. */
	BCryptGenRandom(NULL, serial, sizeof serial, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	serial[0] = (serial[0] & 0x7f) | 0x40;
	start = der_open(to, 0xa0);
	der_put_number(to, CERT_V3);
	der_close(to, start);
	der_put(to, DER_INTEGER, serial, sizeof serial);
	der_put_algorithm(to, algorithm);
	buffer_put(to, name->pbData, name->cbData);
	start = der_open(to, DER_SEQUENCE);
	put_time(to, from);
	put_time(to, until);
	der_close(to, start);
	buffer_put(to, name->pbData, name->cbData);
	buffer_put(to, public_key->data, public_key->size);
	if (extensions && extensions->cExtension)
		put_extensions(to, extensions);
	der_close(to, whole);
	return !to->failed;
}

/* What a certificate says of the key behind a provider's handle. */
static void name_provider(HCRYPTPROV provider, DWORD use, WCHAR container[MAX_PATH], WCHAR name[MAX_PATH], CRYPT_KEY_PROV_INFO *info)
{
	char text[MAX_PATH];
	DWORD size = sizeof text;

	ZeroMemory(info, sizeof *info);
	if (CryptGetProvParam(provider, PP_CONTAINER, (BYTE *)text, &size, 0) && MultiByteToWideChar(CP_ACP, 0, text, -1, container, MAX_PATH))
		info->pwszContainerName = container;
	size = sizeof text;
	if (CryptGetProvParam(provider, PP_NAME, (BYTE *)text, &size, 0) && MultiByteToWideChar(CP_ACP, 0, text, -1, name, MAX_PATH))
		info->pwszProvName = name;
	size = sizeof info->dwProvType;
	CryptGetProvParam(provider, PP_PROVTYPE, (BYTE *)&info->dwProvType, &size, 0);
	info->dwKeySpec = use;
}

PCCERT_CONTEXT WINAPI CertCreateSelfSignCertificate(HCRYPTPROV_OR_NCRYPT_KEY_HANDLE handle, PCERT_NAME_BLOB subject, DWORD flags, PCRYPT_KEY_PROV_INFO named,
	PCRYPT_ALGORITHM_IDENTIFIER algorithm, PSYSTEMTIME start, PSYSTEMTIME end, PCERT_EXTENSIONS extensions)
{
	CRYPT_ALGORITHM_IDENTIFIER usual = {(LPSTR)szOID_RSA_SHA1RSA};
	CRYPT_KEY_PROV_INFO info = {0};
	WCHAR container[MAX_PATH], provider_name[MAX_PATH];
	struct buffer public_key = {0}, body = {0}, signature = {0}, whole = {0};
	const CERT_CONTEXT *certificate = NULL;
	struct private_key key;
	const BOOL own = !handle;
	SYSTEMTIME from, until;
	FILETIME moment;
	BOOL done;

	if (!subject || (!subject->pbData && !named)) {
		SetLastError((DWORD)E_INVALIDARG);
		return NULL;
	}
	if (named)
		info = *named;
	if (own) {
		if (!info.pwszContainerName) {
			new_container(container);
			info.pwszContainerName = container;
		}
		if (!info.dwProvType)
			info.dwProvType = PROV_RSA_FULL;
		if (!info.dwKeySpec)
			info.dwKeySpec = AT_SIGNATURE;
		if (!find_or_make_key(&info, &key))
			return NULL;
	} else {
		key = given_key(handle, named && named->dwKeySpec ? named->dwKeySpec : AT_SIGNATURE);
		if (!named && key.use != CERT_NCRYPT_KEY_SPEC)
			name_provider(key.handle, key.use, container, provider_name, &info);
	}
	GetSystemTime(&from);
	if (start)
		from = *start;
	until = from;
	if (end) {
		until = *end;
	} else {
		/* A year, which from the twenty-ninth of February ends on the first of March. */
		++until.wYear;
		if (!SystemTimeToFileTime(&until, &moment)) {
			until.wMonth = 3;
			until.wDay = 1;
		}
	}
	if (!algorithm)
		algorithm = &usual;
	done = export_public_key(&key, &public_key) && put_certificate(&body, subject, algorithm, &from, &until, &public_key, extensions);
	if (done && !(flags & CERT_CREATE_SELFSIGN_NO_SIGN))
		done = sign_bytes(&key, (struct span){body.data, body.size}, algorithm, &signature);
	if (done && put_signed(&whole, (struct span){body.data, body.size}, algorithm, &signature))
		certificate = CertCreateCertificateContext(X509_ASN_ENCODING, whole.data, whole.size);
	if (certificate && !(flags & CERT_CREATE_SELFSIGN_NO_KEY_INFO) && info.pwszContainerName)
		CertSetCertificateContextProperty(certificate, CERT_KEY_PROV_INFO_PROP_ID, 0, &info);
	buffer_free(&public_key);
	buffer_free(&body);
	buffer_free(&signature);
	buffer_free(&whole);
	if (own)
		release_key(&key);
	return certificate;
}
