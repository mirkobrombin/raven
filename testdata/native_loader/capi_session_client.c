#include <windows.h>
#include <wincrypt.h>

/* CryptoAPI session keys: an AES-128 key imported as a PLAINTEXTKEYBLOB encrypts the first block of the CBC vector of NIST SP 800-38A
   (F.2.1) from its IV; a generated AES-256 key pads a final message to the next block, decrypts it back and exports as the length a
   PLAINTEXTKEYBLOB of it needs. */

static const BYTE key[16] = {0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6, 0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c};
static const BYTE iv[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
static const BYTE plain[16] = {0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96, 0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a};
static const BYTE cipher[16] = {0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46, 0xce, 0xe9, 0x8e, 0x9b, 0x12, 0xe9, 0x19, 0x7d};

static int same(const BYTE *left, const BYTE *right, DWORD length)
{
	for (DWORD at = 0; at < length; ++at)
		if (left[at] != right[at])
			return 0;
	return 1;
}

static int known_vector(HCRYPTPROV provider)
{
	struct {
		BLOBHEADER header;
		DWORD length;
		BYTE secret[16];
	} blob = {{PLAINTEXTKEYBLOB, CUR_BLOB_VERSION, 0, CALG_AES_128}, 16, {0}};
	HCRYPTKEY session;
	BYTE data[32];
	DWORD length = 16, value = 0, size = sizeof(value);
	for (int at = 0; at < 16; ++at)
		blob.secret[at] = key[at];
	if (!CryptImportKey(provider, (BYTE *)&blob, sizeof(blob), 0, 0, &session))
		return 1;
	if (!CryptGetKeyParam(session, KP_KEYLEN, (BYTE *)&value, &size, 0) || value != 128)
		return 2;
	if (!CryptSetKeyParam(session, KP_IV, (BYTE *)iv, 0))
		return 3;
	for (int at = 0; at < 16; ++at)
		data[at] = plain[at];
	if (!CryptEncrypt(session, 0, FALSE, 0, data, &length, sizeof(data)) || length != 16 || !same(data, cipher, 16))
		return 4;
	CryptDestroyKey(session);
	return 0;
}

static int round_trip(HCRYPTPROV provider)
{
	static const char message[] = "nineteen characters";
	HCRYPTKEY session;
	BYTE data[48], exported[64];
	DWORD length = sizeof(message) - 1, needed = length, size = sizeof(exported);
	if (!CryptGenKey(provider, CALG_AES_256, CRYPT_EXPORTABLE, &session))
		return 10;
	if (!CryptEncrypt(session, 0, TRUE, 0, NULL, &needed, 0) || needed != 32)
		return 11;
	for (DWORD at = 0; at < length; ++at)
		data[at] = (BYTE)message[at];
	if (CryptEncrypt(session, 0, TRUE, 0, data, &length, 16) || GetLastError() != ERROR_MORE_DATA || length != 32)
		return 12;
	length = sizeof(message) - 1;
	if (!CryptEncrypt(session, 0, TRUE, 0, data, &length, sizeof(data)) || length != 32)
		return 13;
	if (!CryptDecrypt(session, 0, TRUE, 0, data, &length) || length != sizeof(message) - 1 || !same(data, (const BYTE *)message, length))
		return 14;
	if (!CryptExportKey(session, 0, PLAINTEXTKEYBLOB, 0, exported, &size) || size != 12 + 32 || exported[0] != PLAINTEXTKEYBLOB)
		return 15;
	CryptDestroyKey(session);
	return 0;
}

/* An RSA pair encrypts a short text with either padding and gives it back, and seals a session key that comes back the same. */
static int key_pair(HCRYPTPROV provider)
{
	static const char message[] = "nineteen characters";
	static const DWORD paddings[] = {0, CRYPT_OAEP};
	HCRYPTKEY pair, session, again;
	BYTE data[128], sealed[256], one[64], other[64];
	DWORD length, size = sizeof(length), one_size = sizeof(one), other_size = sizeof(other);
	if (!CryptGenKey(provider, AT_KEYEXCHANGE, 1024 << 16 | CRYPT_EXPORTABLE, &pair))
		return 30;
	if (!CryptGetKeyParam(pair, KP_BLOCKLEN, (BYTE *)&length, &size, 0) || length != 1024)
		return 31;
	for (int turn = 0; turn < 2; ++turn) {
		for (DWORD at = 0; at < sizeof(message); ++at)
			data[at] = (BYTE)message[at];
		length = sizeof(message);
		if (CryptEncrypt(pair, 0, TRUE, paddings[turn], data, &length, 64) || GetLastError() != ERROR_MORE_DATA || length != 128)
			return 32;
		length = sizeof(message);
		if (!CryptEncrypt(pair, 0, TRUE, paddings[turn], data, &length, sizeof(data)) || length != 128)
			return 33;
		if (!CryptDecrypt(pair, 0, TRUE, paddings[turn], data, &length) || length != sizeof(message) || !same(data, (const BYTE *)message, length))
			return 34;
	}
	size = sizeof(sealed);
	if (!CryptGenKey(provider, CALG_AES_256, CRYPT_EXPORTABLE, &session) || !CryptExportKey(session, pair, SIMPLEBLOB, 0, sealed, &size))
		return 35;
	if (!CryptImportKey(provider, sealed, size, pair, CRYPT_EXPORTABLE, &again))
		return 36;
	if (!CryptExportKey(session, 0, PLAINTEXTKEYBLOB, 0, one, &one_size) || !CryptExportKey(again, 0, PLAINTEXTKEYBLOB, 0, other, &other_size) ||
		one_size != other_size || !same(one, other, one_size))
		return 37;
	CryptDestroyKey(again);
	CryptDestroyKey(session);
	CryptDestroyKey(pair);
	return 0;
}

/* The secret of the key a hash of "password" gives. */
static int derives(HCRYPTPROV provider, ALG_ID algorithm, ALG_ID from, DWORD flags, const BYTE *secret, DWORD length)
{
	HCRYPTHASH hash;
	HCRYPTKEY session;
	struct {
		BLOBHEADER header;
		DWORD length;
		BYTE secret[64];
	} blob;
	DWORD size = sizeof blob;
	if (!CryptCreateHash(provider, from, 0, 0, &hash) || !CryptHashData(hash, (const BYTE *)"password", 8, 0) ||
		!CryptDeriveKey(provider, algorithm, hash, flags | CRYPT_EXPORTABLE, &session) || !CryptExportKey(session, 0, PLAINTEXTKEYBLOB, 0, (BYTE *)&blob, &size))
		return 0;
	CryptDestroyKey(session);
	CryptDestroyHash(hash);
	return blob.header.aiKeyAlg == algorithm && blob.length == length && same(blob.secret, secret, length);
}

/* The start of the hash is the key; AES from SHA-1 takes the hashes of two blocks the hash is mixed into, as CryptDeriveKey's page says. */
static int derived(HCRYPTPROV provider)
{
	static const BYTE sha1[16] = {0x5b, 0xaa, 0x61, 0xe4, 0xc9, 0xb9, 0x3f, 0x3f, 0x06, 0x82, 0x25, 0x0b, 0x6c, 0xf8, 0x33, 0x1b};
	static const BYTE mixed[32] = {0xa3, 0xbc, 0x50, 0x87, 0x53, 0x27, 0x48, 0x27, 0xcf, 0x25, 0x15, 0x60, 0x0e, 0xae, 0xa3, 0x2c,
		0x22, 0x6a, 0x78, 0x95, 0xc0, 0x53, 0x3f, 0xcc, 0x0a, 0x67, 0xde, 0x05, 0x4e, 0x48, 0x22, 0xf0};
	static const BYTE sha2[32] = {0x5e, 0x88, 0x48, 0x98, 0xda, 0x28, 0x04, 0x71, 0x51, 0xd0, 0xe5, 0x6f, 0x8d, 0xc6, 0x29, 0x27,
		0x73, 0x60, 0x3d, 0x0d, 0x6a, 0xab, 0xbd, 0xd6, 0x2a, 0x11, 0xef, 0x72, 0x1d, 0x15, 0x42, 0xd8};
	HCRYPTKEY session;
	if (!derives(provider, CALG_RC4, CALG_SHA1, 0, sha1, 16) || !derives(provider, CALG_RC4, CALG_SHA1, 40 << 16, sha1, 5))
		return 40;
	if (!derives(provider, CALG_AES_128, CALG_SHA1, 0, mixed, 16) || !derives(provider, CALG_AES_256, CALG_SHA1, 0, mixed, 32))
		return 41;
	if (!derives(provider, CALG_AES_128, CALG_SHA_256, 0, sha2, 16) || !derives(provider, CALG_AES_256, CALG_SHA_256, 0, sha2, 32))
		return 42;
	if (CryptDeriveKey(provider, CALG_AES_128, 0, 0, &session) || GetLastError() != (DWORD)NTE_BAD_HASH)
		return 43;
	return 0;
}

int raven_entry(void)
{
	HCRYPTPROV provider;
	if (!CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
		return 20;
	int result = known_vector(provider);
	if (!result)
		result = round_trip(provider);
	if (!result)
		result = key_pair(provider);
	if (!result)
		result = derived(provider);
	CryptReleaseContext(provider, 0);
	return result;
}
