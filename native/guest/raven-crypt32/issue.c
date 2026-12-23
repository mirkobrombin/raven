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
