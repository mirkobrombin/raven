/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "crypt_private.h"

/* The digest each algorithm stands for: the digest's own identifier, and those of the RSA and ECDSA signatures over it. */
static const struct {
	LPCWSTR name;
	const char *digest, *rsa, *ecdsa;
} digests[] = {
	{BCRYPT_SHA256_ALGORITHM, szOID_NIST_sha256, szOID_RSA_SHA256RSA, szOID_ECDSA_SHA256},
	{BCRYPT_SHA1_ALGORITHM, szOID_OIWSEC_sha1, szOID_RSA_SHA1RSA, szOID_ECDSA_SHA1},
	{BCRYPT_SHA384_ALGORITHM, szOID_NIST_sha384, szOID_RSA_SHA384RSA, szOID_ECDSA_SHA384},
	{BCRYPT_SHA512_ALGORITHM, szOID_NIST_sha512, szOID_RSA_SHA512RSA, szOID_ECDSA_SHA512},
	{BCRYPT_MD5_ALGORITHM, szOID_RSA_MD5, szOID_RSA_MD5RSA, ""},
	{BCRYPT_SHA1_ALGORITHM, szOID_OIWSEC_sha1RSASign, "", ""},
};

static const struct {
	const char *oid;
	DWORD bytes;
	ULONG sign, agree;
	LPCWSTR sign_name, agree_name;
} curves[] = {
	{szOID_ECC_CURVE_P256, 32, BCRYPT_ECDSA_PUBLIC_P256_MAGIC, BCRYPT_ECDH_PUBLIC_P256_MAGIC, BCRYPT_ECDSA_P256_ALGORITHM, BCRYPT_ECDH_P256_ALGORITHM},
	{szOID_ECC_CURVE_P384, 48, BCRYPT_ECDSA_PUBLIC_P384_MAGIC, BCRYPT_ECDH_PUBLIC_P384_MAGIC, BCRYPT_ECDSA_P384_ALGORITHM, BCRYPT_ECDH_P384_ALGORITHM},
	{szOID_ECC_CURVE_P521, 66, BCRYPT_ECDSA_PUBLIC_P521_MAGIC, BCRYPT_ECDH_PUBLIC_P521_MAGIC, BCRYPT_ECDSA_P521_ALGORITHM, BCRYPT_ECDH_P521_ALGORITHM},
};

LPCWSTR hash_name(const char *oid)
{
	DWORD at;

	for (at = 0; at < ARRAYSIZE(digests); ++at)
		if (!lstrcmpA(oid, digests[at].digest) || !lstrcmpA(oid, digests[at].rsa) || !lstrcmpA(oid, digests[at].ecdsa))
			return digests[at].name;
	return NULL;
}

/* Digests the parts one after the other; the size of the digest, or zero. */
DWORD hash_bytes(LPCWSTR name, const struct span *parts, DWORD count, BYTE *digest)
{
	BCRYPT_ALG_HANDLE algorithm = NULL;
	BCRYPT_HASH_HANDLE hash = NULL;
	DWORD size = 0, got, at;

	if (!name || BCryptOpenAlgorithmProvider(&algorithm, name, NULL, 0)) {
		SetLastError((DWORD)NTE_BAD_ALGID);
		return 0;
	}
	if (!BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH, (BYTE *)&size, sizeof size, &got, 0) && size <= LARGEST_HASH &&
		!BCryptCreateHash(algorithm, &hash, NULL, 0, NULL, 0, 0)) {
		for (at = 0; at < count; ++at)
			if (parts[at].size)
				BCryptHashData(hash, (BYTE *)parts[at].data, parts[at].size, 0);
		if (BCryptFinishHash(hash, digest, size, 0))
			size = 0;
		BCryptDestroyHash(hash);
	} else {
		size = 0;
	}
	BCryptCloseAlgorithmProvider(algorithm, 0);
	return size;
}

static BCRYPT_KEY_HANDLE import_blob(LPCWSTR algorithm_name, LPCWSTR kind, struct buffer *blob)
{
	BCRYPT_ALG_HANDLE algorithm = NULL;
	BCRYPT_KEY_HANDLE key = NULL;

	if (!blob->failed && !BCryptOpenAlgorithmProvider(&algorithm, algorithm_name, NULL, 0)) {
		if (BCryptImportKeyPair(algorithm, NULL, kind, &key, blob->data, blob->size, 0))
			key = NULL;
		BCryptCloseAlgorithmProvider(algorithm, 0);
	}
	buffer_free(blob);
	return key;
}

static struct span without_zeros(struct span number)
{
	while (number.size && !*number.data) {
		++number.data;
		--number.size;
	}
	return number;
}
