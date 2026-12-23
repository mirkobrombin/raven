/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "crypt_private.h"

typedef SECURITY_STATUS(WINAPI *open_provider_function)(NCRYPT_PROV_HANDLE *, LPCWSTR, DWORD);
typedef SECURITY_STATUS(WINAPI *open_key_function)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE *, LPCWSTR, DWORD, DWORD);
typedef SECURITY_STATUS(WINAPI *free_function)(NCRYPT_HANDLE);
typedef SECURITY_STATUS(WINAPI *export_function)(NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE, LPCWSTR, void *, BYTE *, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS(WINAPI *sign_function)(NCRYPT_KEY_HANDLE, void *, BYTE *, DWORD, BYTE *, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS(WINAPI *decrypt_function)(NCRYPT_KEY_HANDLE, BYTE *, DWORD, void *, BYTE *, DWORD, DWORD *, DWORD);

/* The key storage imports this library, so it is found when a key of its own is used and not before. */
FARPROC storage_function(const char *name)
{
	const HMODULE storage = LoadLibraryW(L"ncrypt.dll");
	return storage ? GetProcAddress(storage, name) : NULL;
}

static void reverse(BYTE *bytes, DWORD size)
{
	DWORD at;

	for (at = 0; at < size / 2; ++at) {
		const BYTE byte = bytes[at];
		bytes[at] = bytes[size - 1 - at];
		bytes[size - 1 - at] = byte;
	}
}

static BOOL sign_with_provider(const struct private_key *key, LPCWSTR hash, const BYTE *digest, struct buffer *signature)
{
	const ALG_ID algorithm = !lstrcmpW(hash, BCRYPT_SHA256_ALGORITHM) ? CALG_SHA_256 : !lstrcmpW(hash, BCRYPT_SHA384_ALGORITHM) ? CALG_SHA_384 :
		!lstrcmpW(hash, BCRYPT_SHA512_ALGORITHM) ? CALG_SHA_512 : !lstrcmpW(hash, BCRYPT_MD5_ALGORITHM) ? CALG_MD5 : CALG_SHA1;
	const DWORD use = key->use ? key->use : AT_SIGNATURE;
	HCRYPTHASH object;
	BYTE *bytes = NULL;
	DWORD size = 0;
	BOOL done;

	if (!CryptCreateHash(key->handle, algorithm, 0, 0, &object))
		return FALSE;
	done = CryptSetHashParam(object, HP_HASHVAL, digest, 0) && CryptSignHashW(object, use, NULL, 0, NULL, &size) &&
		(bytes = crypt_allocate(size)) && CryptSignHashW(object, use, NULL, 0, bytes, &size);
	if (done) {
		/* A provider writes the number with its last byte first, the encodings with its first. */
		reverse(bytes, size);
		buffer_put(signature, bytes, size);
	}
	crypt_free(bytes);
	CryptDestroyHash(object);
	return done && !signature->failed;
}

/* The two halves of an elliptic curve signature as ECDSA-Sig-Value ::= SEQUENCE { r INTEGER, s INTEGER }. */
static void put_halves(struct buffer *to, const BYTE *bytes, DWORD half)
{
	static const BYTE zero;
	const DWORD whole = der_open(to, DER_SEQUENCE);
	DWORD part, skip, start;

	for (part = 0; part < 2; ++part, bytes += half) {
		for (skip = 0; skip + 1 < half && !bytes[skip]; ++skip)
			;
		start = der_open(to, DER_INTEGER);
		if (bytes[skip] & 0x80)
			buffer_put(to, &zero, 1);
		buffer_put(to, bytes + skip, half - skip);
		der_close(to, start);
	}
	der_close(to, whole);
}

static BOOL sign_with_storage(const struct private_key *key, const CRYPT_ALGORITHM_IDENTIFIER *algorithm, LPCWSTR hash, const BYTE *digest,
	DWORD digest_size, struct buffer *signature)
{
	const sign_function sign = (sign_function)storage_function("NCryptSignHash");
	const BOOL curve = !lstrcmpA(algorithm->pszObjId, szOID_ECC_PUBLIC_KEY) || !lstrcmpA(algorithm->pszObjId, szOID_ECDSA_SPECIFIED) ||
		!lstrcmpA(algorithm->pszObjId, szOID_ECDSA_SHA1) || !lstrcmpA(algorithm->pszObjId, szOID_ECDSA_SHA256) ||
		!lstrcmpA(algorithm->pszObjId, szOID_ECDSA_SHA384) || !lstrcmpA(algorithm->pszObjId, szOID_ECDSA_SHA512);
	BCRYPT_PKCS1_PADDING_INFO pkcs1 = {hash};
	BCRYPT_PSS_PADDING_INFO pss = {hash, digest_size};
	void *padding = curve ? NULL : (void *)&pkcs1;
	DWORD flags = curve ? 0 : BCRYPT_PAD_PKCS1, size = 0;
	SECURITY_STATUS status;
	BYTE *bytes = NULL;

	if (!lstrcmpA(algorithm->pszObjId, szOID_RSA_SSA_PSS)) {
		padding = &pss;
		flags = BCRYPT_PAD_PSS;
	}
	if (!sign)
		return FALSE;
	status = sign(key->handle, padding, (BYTE *)digest, digest_size, NULL, 0, &size, flags);
	if (!status && !(bytes = crypt_allocate(size)))
		status = NTE_NO_MEMORY;
	if (!status)
		status = sign(key->handle, padding, (BYTE *)digest, digest_size, bytes, size, &size, flags);
	if (!status && curve)
		put_halves(signature, bytes, size / 2);
	else if (!status)
		buffer_put(signature, bytes, size);
	crypt_free(bytes);
	if (status)
		SetLastError((DWORD)status);
	return !status && !signature->failed;
}

/* Signs a digest; the signature comes as the encodings hold it. */
BOOL sign_digest(const struct private_key *key, const CRYPT_ALGORITHM_IDENTIFIER *algorithm, LPCWSTR hash, const BYTE *digest, DWORD digest_size,
	struct buffer *signature)
{
	if (key->use == CERT_NCRYPT_KEY_SPEC)
		return sign_with_storage(key, algorithm, hash, digest, digest_size, signature);
	return sign_with_provider(key, hash, digest, signature);
}

/* Takes what was encrypted with the RSA public key of a pair out with its private one. */
BOOL decrypt_key(const struct private_key *key, struct span encrypted, struct buffer *out)
{
	const DWORD use = key->use ? key->use : AT_KEYEXCHANGE;
	decrypt_function decrypt;
	SECURITY_STATUS status;
	HCRYPTKEY pair;
	DWORD size = encrypted.size;
	BYTE *bytes = crypt_allocate(size);
	BOOL done = FALSE;

	if (!bytes)
		return FALSE;
	if (key->use == CERT_NCRYPT_KEY_SPEC) {
		decrypt = (decrypt_function)storage_function("NCryptDecrypt");
		status = decrypt ? decrypt(key->handle, (BYTE *)encrypted.data, encrypted.size, NULL, bytes, size, &size, NCRYPT_PAD_PKCS1_FLAG) : NTE_FAIL;
		done = !status;
		if (status)
			SetLastError((DWORD)status);
	} else if (CryptGetUserKey(key->handle, use, &pair)) {
		CopyMemory(bytes, encrypted.data, size);
		reverse(bytes, size);
		done = CryptDecrypt(pair, 0, TRUE, 0, bytes, &size);
		CryptDestroyKey(pair);
	}
	if (done)
		buffer_put(out, bytes, size);
	SecureZeroMemory(bytes, encrypted.size);
	crypt_free(bytes);
	return done && !out->failed;
}

void release_key(const struct private_key *key)
{
	if (key->use != CERT_NCRYPT_KEY_SPEC) {
		CryptReleaseContext(key->handle, 0);
		return;
	}
	const free_function release = (free_function)storage_function("NCryptFreeObject");
	if (release)
		release(key->handle);
}

static BOOL open_stored_key(const CRYPT_KEY_PROV_INFO *info, struct private_key *key)
{
	const open_provider_function open_provider = (open_provider_function)storage_function("NCryptOpenStorageProvider");
	const open_key_function open_key = (open_key_function)storage_function("NCryptOpenKey");
	const free_function release = (free_function)storage_function("NCryptFreeObject");
	NCRYPT_PROV_HANDLE provider;
	NCRYPT_KEY_HANDLE handle = 0;
	SECURITY_STATUS status;

	if (!open_provider || !open_key || !release)
		return FALSE;
	status = open_provider(&provider, info->pwszProvName, 0);
	if (!status) {
		status = open_key(provider, &handle, info->pwszContainerName, info->dwKeySpec, info->dwFlags & CRYPT_MACHINE_KEYSET ? NCRYPT_MACHINE_KEY_FLAG : 0);
		release(provider);
	}
	if (status) {
		SetLastError((DWORD)status);
		return FALSE;
	}
	key->handle = handle;
	key->use = CERT_NCRYPT_KEY_SPEC;
	return TRUE;
}

/* The private key of a certificate. Provider information without a provider type names a key of the key storage. */
BOOL certificate_key(const CERT_CONTEXT *certificate, struct private_key *key, BOOL *release)
{
	CRYPT_KEY_PROV_INFO *info = NULL;
	HCRYPTPROV_OR_NCRYPT_KEY_HANDLE handle;
	DWORD size = 0;
	BOOL stored = FALSE, done = FALSE;

	if (CertGetCertificateContextProperty(certificate, CERT_KEY_PROV_INFO_PROP_ID, NULL, &size) && (info = crypt_allocate(size)) &&
		CertGetCertificateContextProperty(certificate, CERT_KEY_PROV_INFO_PROP_ID, info, &size) && !info->dwProvType) {
		stored = TRUE;
		done = open_stored_key(info, key);
	}
	crypt_free(info);
	*release = TRUE;
	if (stored)
		return done;
	if (!CryptAcquireCertificatePrivateKey(certificate, CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG, NULL, &handle, &key->use, release))
		return FALSE;
	key->handle = handle;
	return TRUE;
}

static void put_unsigned(struct buffer *to, const BYTE *bytes, DWORD size)
{
	static const BYTE zero;
	const DWORD start = der_open(to, DER_INTEGER);

	for (; size > 1 && !*bytes; --size)
		++bytes;
	if (*bytes & 0x80)
		buffer_put(to, &zero, 1);
	buffer_put(to, bytes, size);
	der_close(to, start);
}

/* SubjectPublicKeyInfo ::= SEQUENCE { algorithm, subjectPublicKey BIT STRING }, with no bit unused. */
static void put_rsa(struct buffer *to, const BYTE *modulus, DWORD modulus_size, const BYTE *exponent, DWORD exponent_size)
{
	static const BYTE unused;
	const CRYPT_ALGORITHM_IDENTIFIER algorithm = {szOID_RSA_RSA};
	const DWORD whole = der_open(to, DER_SEQUENCE);
	DWORD bits, key;

	der_put_algorithm(to, &algorithm);
	bits = der_open(to, DER_BITS);
	buffer_put(to, &unused, 1);
	key = der_open(to, DER_SEQUENCE);
	put_unsigned(to, modulus, modulus_size);
	put_unsigned(to, exponent, exponent_size);
	der_close(to, key);
	der_close(to, bits);
	der_close(to, whole);
}
