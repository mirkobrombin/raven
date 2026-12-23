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
