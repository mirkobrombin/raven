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

/* RSAPublicKey ::= SEQUENCE { modulus INTEGER, publicExponent INTEGER } */
static BCRYPT_KEY_HANDLE import_rsa(struct span bits)
{
	struct element key, modulus, exponent;
	BCRYPT_RSAKEY_BLOB header = {BCRYPT_RSAPUBLIC_MAGIC};
	struct buffer blob = {0};

	if (!der_expect(&bits, DER_SEQUENCE, &key) || !der_expect(&key.content, DER_INTEGER, &modulus) ||
		!der_expect(&key.content, DER_INTEGER, &exponent))
		return NULL;
	modulus.content = without_zeros(modulus.content);
	exponent.content = without_zeros(exponent.content);
	header.BitLength = modulus.content.size * 8;
	header.cbPublicExp = exponent.content.size;
	header.cbModulus = modulus.content.size;
	buffer_put(&blob, &header, sizeof header);
	buffer_put(&blob, exponent.content.data, exponent.content.size);
	buffer_put(&blob, modulus.content.data, modulus.content.size);
	return import_blob(BCRYPT_RSA_ALGORITHM, BCRYPT_RSAPUBLIC_BLOB, &blob);
}

static BCRYPT_KEY_HANDLE import_curve(struct span parameters, struct span point, BOOL agree)
{
	struct element curve;
	struct buffer blob = {0};
	char oid[64];
	DWORD at;

	if (!der_expect(&parameters, DER_OID, &curve) || !der_oid_text(curve.content, oid, sizeof oid))
		return NULL;
	for (at = 0; at < ARRAYSIZE(curves); ++at)
		if (!lstrcmpA(oid, curves[at].oid)) {
			const BCRYPT_ECCKEY_BLOB header = {agree ? curves[at].agree : curves[at].sign, curves[at].bytes};
			/* Only the point written with both of its coordinates. */
			if (point.size != 1 + 2 * curves[at].bytes || point.data[0] != 4)
				break;
			buffer_put(&blob, &header, sizeof header);
			buffer_put(&blob, point.data + 1, point.size - 1);
			return import_blob(agree ? curves[at].agree_name : curves[at].sign_name, BCRYPT_ECCPUBLIC_BLOB, &blob);
		}
	return NULL;
}

BOOL WINAPI CryptImportPublicKeyInfoEx2(DWORD encoding, PCERT_PUBLIC_KEY_INFO info, DWORD flags, void *reserved, BCRYPT_KEY_HANDLE *key)
{
	const struct span bits = {info->PublicKey.pbData, info->PublicKey.cbData};
	const struct span parameters = {info->Algorithm.Parameters.pbData, info->Algorithm.Parameters.cbData};

	*key = NULL;
	if ((encoding & 0xffff) != X509_ASN_ENCODING) {
		SetLastError(ERROR_FILE_NOT_FOUND);
		return FALSE;
	}
	if (!lstrcmpA(info->Algorithm.pszObjId, szOID_RSA_RSA) || !lstrcmpA(info->Algorithm.pszObjId, szOID_RSA_SSA_PSS))
		*key = import_rsa(bits);
	else if (!lstrcmpA(info->Algorithm.pszObjId, szOID_ECC_PUBLIC_KEY))
		*key = import_curve(parameters, bits, (flags & CRYPT_OID_INFO_PUBKEY_ENCRYPT_KEY_FLAG) != 0);
	else {
		SetLastError(ERROR_FILE_NOT_FOUND);
		return FALSE;
	}
	if (*key)
		return TRUE;
	SetLastError((DWORD)NTE_BAD_PUBLIC_KEY);
	return FALSE;
}

/* RSASSA-PSS-params ::= SEQUENCE { [0] hash, [1] mask, [2] salt length INTEGER, [3] trailer }, each with SHA-1's values when left out. */
static void read_pss(struct span parameters, LPCWSTR *hash, DWORD *salt)
{
	struct element all, part, inner;
	char oid[64];

	*salt = 20;
	*hash = BCRYPT_SHA1_ALGORITHM;
	if (!der_expect(&parameters, DER_SEQUENCE, &all))
		return;
	while (der_next(&all.content, &part))
		if (part.tag == 0xa0 && der_expect(&part.content, DER_SEQUENCE, &inner) && der_expect(&inner.content, DER_OID, &part) &&
			der_oid_text(part.content, oid, sizeof oid))
			*hash = hash_name(oid);
		else if (part.tag == 0xa2 && der_expect(&part.content, DER_INTEGER, &inner) && inner.content.size && inner.content.size <= 2)
			*salt = inner.content.size == 1 ? inner.content.data[0] : inner.content.data[0] << 8 | inner.content.data[1];
}

/* ECDSA-Sig-Value ::= SEQUENCE { r INTEGER, s INTEGER }, as the two numbers side by side, each as long as the curve's. */
static BOOL raw_signature(struct span signature, DWORD size, struct buffer *out)
{
	static const BYTE zeros[66];
	struct element both, number;
	struct span digits;
	int at;

	if (!der_expect(&signature, DER_SEQUENCE, &both))
		return FALSE;
	for (at = 0; at < 2; ++at) {
		if (!der_expect(&both.content, DER_INTEGER, &number))
			return FALSE;
		digits = without_zeros(number.content);
		if (digits.size > size)
			return FALSE;
		buffer_put(out, zeros, size - digits.size);
		buffer_put(out, digits.data, digits.size);
	}
	return !out->failed;
}

/* Checks a signature, in the byte order the encodings use, over a digest. */
BOOL verify_hash(const CERT_PUBLIC_KEY_INFO *info, const CRYPT_ALGORITHM_IDENTIFIER *signature_algorithm, LPCWSTR hash, const BYTE *digest,
	DWORD digest_size, struct span signature)
{
	BCRYPT_KEY_HANDLE key;
	NTSTATUS status = STATUS_INVALID_PARAMETER;
	DWORD bits = 0, got;

	if (!CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING, (CERT_PUBLIC_KEY_INFO *)info, 0, NULL, &key))
		return FALSE;
	if (!lstrcmpA(info->Algorithm.pszObjId, szOID_ECC_PUBLIC_KEY)) {
		struct buffer raw = {0};
		BCryptGetProperty(key, BCRYPT_KEY_LENGTH, (BYTE *)&bits, sizeof bits, &got, 0);
		if (bits <= 521 && raw_signature(signature, (bits + 7) / 8, &raw))
			status = BCryptVerifySignature(key, NULL, (BYTE *)digest, digest_size, raw.data, raw.size, 0);
		buffer_free(&raw);
	} else if (signature_algorithm && !lstrcmpA(signature_algorithm->pszObjId, szOID_RSA_SSA_PSS)) {
		const struct span parameters = {signature_algorithm->Parameters.pbData, signature_algorithm->Parameters.cbData};
		BCRYPT_PSS_PADDING_INFO padding;
		read_pss(parameters, &padding.pszAlgId, &padding.cbSalt);
		status = BCryptVerifySignature(key, &padding, (BYTE *)digest, digest_size, (BYTE *)signature.data, signature.size, BCRYPT_PAD_PSS);
	} else {
		BCRYPT_PKCS1_PADDING_INFO padding = {hash};
		status = BCryptVerifySignature(key, &padding, (BYTE *)digest, digest_size, (BYTE *)signature.data, signature.size, BCRYPT_PAD_PKCS1);
	}
	BCryptDestroyKey(key);
	if (!status)
		return TRUE;
	SetLastError((DWORD)NTE_BAD_SIGNATURE);
	return FALSE;
}
