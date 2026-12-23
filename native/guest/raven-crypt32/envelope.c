/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

/* The ciphers a message's content may be under, all with their blocks chained and the starting block as parameter. */
static const struct cipher {
	const char *oid;
	LPCWSTR name;
	DWORD key, block;
} ciphers[] = {
	{szOID_NIST_AES256_CBC, BCRYPT_AES_ALGORITHM, 32, 16},
	{szOID_NIST_AES192_CBC, BCRYPT_AES_ALGORITHM, 24, 16},
	{szOID_NIST_AES128_CBC, BCRYPT_AES_ALGORITHM, 16, 16},
	{szOID_RSA_DES_EDE3_CBC, BCRYPT_3DES_ALGORITHM, 24, 8},
	{szOID_OIWSEC_desCBC, BCRYPT_DES_ALGORITHM, 8, 8},
};

static const struct cipher *find_cipher(const struct buffer *algorithm, struct span *parameters)
{
	char oid[LONGEST_OID];
	DWORD at;

	if (read_algorithm((struct span){algorithm->data, algorithm->size}, oid, sizeof oid, parameters))
		for (at = 0; at < ARRAYSIZE(ciphers); ++at)
			if (!lstrcmpA(oid, ciphers[at].oid))
				return &ciphers[at];
	SetLastError((DWORD)CRYPT_E_UNKNOWN_ALGO);
	return NULL;
}

/* Runs the content through the cipher in one direction. */
static BOOL run_cipher(const struct cipher *cipher, struct span key, const BYTE *start, BOOL encrypt, struct span from, struct buffer *out)
{
	BCRYPT_ALG_HANDLE algorithm = NULL;
	BCRYPT_KEY_HANDLE object = NULL;
	BYTE chain[16], *bytes = crypt_allocate(from.size + cipher->block);
	DWORD size = 0;
	NTSTATUS status = STATUS_NO_MEMORY;

	CopyMemory(chain, start, cipher->block);
	if (bytes && !(status = BCryptOpenAlgorithmProvider(&algorithm, cipher->name, NULL, 0)) &&
		!(status = BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE, (BYTE *)BCRYPT_CHAIN_MODE_CBC, sizeof BCRYPT_CHAIN_MODE_CBC, 0)) &&
		!(status = BCryptGenerateSymmetricKey(algorithm, &object, NULL, 0, (BYTE *)key.data, key.size, 0)))
		status = encrypt
			? BCryptEncrypt(object, (BYTE *)from.data, from.size, NULL, chain, cipher->block, bytes, from.size + cipher->block, &size, BCRYPT_BLOCK_PADDING)
			: BCryptDecrypt(object, (BYTE *)from.data, from.size, NULL, chain, cipher->block, bytes, from.size + cipher->block, &size, BCRYPT_BLOCK_PADDING);
	if (object)
		BCryptDestroyKey(object);
	if (algorithm)
		BCryptCloseAlgorithmProvider(algorithm, 0);
	if (!status)
		buffer_put(out, bytes, size);
	else
		SetLastError((DWORD)NTE_BAD_DATA);
	crypt_free(bytes);
	return !status && !out->failed;
}

/* Encrypts the content under a key made for it; the algorithm comes back with the starting block. */
BOOL encrypt_content(struct message *message, struct buffer *key, struct buffer *algorithm, struct buffer *content)
{
	struct span parameters;
	const struct cipher *cipher = find_cipher(&message->algorithm, &parameters);
	BYTE secret[32], start[16];
	DWORD whole;
	BOOL done;

	if (!cipher)
		return FALSE;
	if (BCryptGenRandom(NULL, secret, cipher->key, BCRYPT_USE_SYSTEM_PREFERRED_RNG) || BCryptGenRandom(NULL, start, cipher->block, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) {
		SetLastError((DWORD)NTE_FAIL);
		return FALSE;
	}
	buffer_put(key, secret, cipher->key);
	whole = der_open(algorithm, DER_SEQUENCE);
	der_put_oid(algorithm, cipher->oid);
	der_put(algorithm, DER_OCTETS, start, cipher->block);
	der_close(algorithm, whole);
	done = run_cipher(cipher, (struct span){secret, cipher->key}, start, TRUE, (struct span){message->content.data, message->content.size}, content);
	SecureZeroMemory(secret, sizeof secret);
	return done && !key->failed && !algorithm->failed;
}

/* Takes the content's key out with the recipient's private key, and the content out with that. */
BOOL decrypt_content(struct message *message, const CMSG_CTRL_DECRYPT_PARA *how, const struct recipient_parts *recipient)
{
	const struct private_key pair = {how->hCryptProv, how->dwKeySpec};
	struct span parameters;
	const struct cipher *cipher = find_cipher(&message->algorithm, &parameters);
	struct buffer key = {0}, content = {0};
	struct element start;
	BOOL done;

	if (!cipher || !der_expect(&parameters, DER_OCTETS, &start) || start.content.size != cipher->block || !decrypt_key(&pair, recipient->key, &key))
		return FALSE;
	done = key.size == cipher->key && run_cipher(cipher, (struct span){key.data, key.size}, start.content.data, FALSE,
		(struct span){message->content.data, message->content.size}, &content);
	SecureZeroMemory(key.data, key.size);
	buffer_free(&key);
	if (!done) {
		buffer_free(&content);
		SetLastError((DWORD)NTE_BAD_DATA);
		return FALSE;
	}
	buffer_free(&message->content);
	message->content = content;
	return TRUE;
}
