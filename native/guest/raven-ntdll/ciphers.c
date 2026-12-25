/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: advapi32's numbered functions about the hashes of passwords, which stand on DES with keys of seven bytes, MD4 and
 * RC4. The documents of the SAM protocol (MS-SAMR 2.2.11) and of NTLM (MS-NLMP 3.3) describe what they compute. */
#include "ntdll_private.h"

typedef struct {
	ULONG Length, MaximumLength;
	BYTE *Buffer;
} Bytes;

typedef struct {
	ULONG state[4], count[2];
	BYTE buffer[64], digest[16];
	BYTE spare[32];
} Md4;

void WINAPI MD4Init(Md4 *context);
void WINAPI MD4Update(Md4 *context, const void *data, ULONG size);
void WINAPI MD4Final(Md4 *context);

/* ---- DES (FIPS 46-3) ---- */

static const BYTE key_choice[56] = {57, 49, 41, 33, 25, 17, 9, 1, 58, 50, 42, 34, 26, 18, 10, 2, 59, 51, 43, 35, 27, 19, 11, 3, 60, 52, 44, 36,
	63, 55, 47, 39, 31, 23, 15, 7, 62, 54, 46, 38, 30, 22, 14, 6, 61, 53, 45, 37, 29, 21, 13, 5, 28, 20, 12, 4};
static const BYTE round_choice[48] = {14, 17, 11, 24, 1, 5, 3, 28, 15, 6, 21, 10, 23, 19, 12, 4, 26, 8, 16, 7, 27, 20, 13, 2,
	41, 52, 31, 37, 47, 55, 30, 40, 51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32};
static const BYTE first_order[64] = {58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4, 62, 54, 46, 38, 30, 22, 14, 6, 64, 56, 48, 40, 32, 24, 16, 8,
	57, 49, 41, 33, 25, 17, 9, 1, 59, 51, 43, 35, 27, 19, 11, 3, 61, 53, 45, 37, 29, 21, 13, 5, 63, 55, 47, 39, 31, 23, 15, 7};
static const BYTE last_order[64] = {40, 8, 48, 16, 56, 24, 64, 32, 39, 7, 47, 15, 55, 23, 63, 31, 38, 6, 46, 14, 54, 22, 62, 30, 37, 5, 45, 13, 53, 21, 61, 29,
	36, 4, 44, 12, 52, 20, 60, 28, 35, 3, 43, 11, 51, 19, 59, 27, 34, 2, 42, 10, 50, 18, 58, 26, 33, 1, 41, 9, 49, 17, 57, 25};
static const BYTE widening[48] = {32, 1, 2, 3, 4, 5, 4, 5, 6, 7, 8, 9, 8, 9, 10, 11, 12, 13, 12, 13, 14, 15, 16, 17, 16, 17, 18, 19, 20, 21, 20, 21, 22, 23, 24, 25,
	24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32, 1};
static const BYTE mixing[32] = {16, 7, 20, 21, 29, 12, 28, 17, 1, 15, 23, 26, 5, 18, 31, 10, 2, 8, 24, 14, 32, 27, 3, 9, 19, 13, 30, 6, 22, 11, 4, 25};
static const BYTE boxes[8][64] = {
	{14, 4, 13, 1, 2, 15, 11, 8, 3, 10, 6, 12, 5, 9, 0, 7, 0, 15, 7, 4, 14, 2, 13, 1, 10, 6, 12, 11, 9, 5, 3, 8,
		4, 1, 14, 8, 13, 6, 2, 11, 15, 12, 9, 7, 3, 10, 5, 0, 15, 12, 8, 2, 4, 9, 1, 7, 5, 11, 3, 14, 10, 0, 6, 13},
	{15, 1, 8, 14, 6, 11, 3, 4, 9, 7, 2, 13, 12, 0, 5, 10, 3, 13, 4, 7, 15, 2, 8, 14, 12, 0, 1, 10, 6, 9, 11, 5,
		0, 14, 7, 11, 10, 4, 13, 1, 5, 8, 12, 6, 9, 3, 2, 15, 13, 8, 10, 1, 3, 15, 4, 2, 11, 6, 7, 12, 0, 5, 14, 9},
	{10, 0, 9, 14, 6, 3, 15, 5, 1, 13, 12, 7, 11, 4, 2, 8, 13, 7, 0, 9, 3, 4, 6, 10, 2, 8, 5, 14, 12, 11, 15, 1,
		13, 6, 4, 9, 8, 15, 3, 0, 11, 1, 2, 12, 5, 10, 14, 7, 1, 10, 13, 0, 6, 9, 8, 7, 4, 15, 14, 3, 11, 5, 2, 12},
	{7, 13, 14, 3, 0, 6, 9, 10, 1, 2, 8, 5, 11, 12, 4, 15, 13, 8, 11, 5, 6, 15, 0, 3, 4, 7, 2, 12, 1, 10, 14, 9,
		10, 6, 9, 0, 12, 11, 7, 13, 15, 1, 3, 14, 5, 2, 8, 4, 3, 15, 0, 6, 10, 1, 13, 8, 9, 4, 5, 11, 12, 7, 2, 14},
	{2, 12, 4, 1, 7, 10, 11, 6, 8, 5, 3, 15, 13, 0, 14, 9, 14, 11, 2, 12, 4, 7, 13, 1, 5, 0, 15, 10, 3, 9, 8, 6,
		4, 2, 1, 11, 10, 13, 7, 8, 15, 9, 12, 5, 6, 3, 0, 14, 11, 8, 12, 7, 1, 14, 2, 13, 6, 15, 0, 9, 10, 4, 5, 3},
	{12, 1, 10, 15, 9, 2, 6, 8, 0, 13, 3, 4, 14, 7, 5, 11, 10, 15, 4, 2, 7, 12, 9, 5, 6, 1, 13, 14, 0, 11, 3, 8,
		9, 14, 15, 5, 2, 8, 12, 3, 7, 0, 4, 10, 1, 13, 11, 6, 4, 3, 2, 12, 9, 5, 15, 10, 11, 14, 1, 7, 6, 0, 8, 13},
	{4, 11, 2, 14, 15, 0, 8, 13, 3, 12, 9, 7, 5, 10, 6, 1, 13, 0, 11, 7, 4, 9, 1, 10, 14, 3, 5, 12, 2, 15, 8, 6,
		1, 4, 11, 13, 12, 3, 7, 14, 10, 15, 6, 8, 0, 5, 9, 2, 6, 11, 13, 8, 1, 4, 10, 7, 9, 5, 0, 15, 14, 2, 3, 12},
	{13, 2, 8, 4, 6, 15, 11, 1, 10, 9, 3, 14, 5, 0, 12, 7, 1, 15, 13, 8, 10, 3, 7, 4, 12, 5, 6, 11, 0, 14, 9, 2,
		7, 11, 4, 1, 9, 12, 14, 2, 0, 6, 10, 13, 15, 3, 5, 8, 2, 1, 14, 7, 4, 10, 8, 13, 15, 12, 9, 0, 3, 5, 6, 11}};

/* The bits of a number in another order; both count from the highest one of their width. */
static ULONGLONG reordered(ULONGLONG value, int width, const BYTE *order, int count)
{
	ULONGLONG result = 0;
	for (int at = 0; at < count; ++at)
		result = result << 1 | (value >> (width - order[at]) & 1);
	return result;
}

static ULONG scrambled(ULONG half, ULONGLONG key)
{
	const ULONGLONG wide = reordered(half, 32, widening, 48) ^ key;
	ULONG result = 0;
	for (int box = 0; box < 8; ++box) {
		const BYTE six = (BYTE)(wide >> (42 - 6 * box) & 63);
		result = result << 4 | boxes[box][(six & 32) | (six & 1) << 4 | (six >> 1 & 15)];
	}
	return (ULONG)reordered(result, 32, mixing, 32);
}

static ULONGLONG from_bytes(const BYTE *data, int count)
{
	ULONGLONG value = 0;
	for (int at = 0; at < count; ++at)
		value = value << 8 | data[at];
	return value;
}

/* One block with a key of seven bytes, whose 56 bits are spread over eight with a parity bit nothing looks at. */
static void des(const BYTE *key, const BYTE *in, BYTE *out, BOOL encrypt)
{
	const ULONGLONG packed = from_bytes(key, 7);
	ULONGLONG spread = 0, keys[16], block = reordered(from_bytes(in, 8), 64, first_order, 64);
	for (int at = 0; at < 8; ++at)
		spread = spread << 8 | (packed >> (49 - 7 * at) & 127) << 1;
	const ULONGLONG chosen = reordered(spread, 64, key_choice, 56);
	ULONG high = (ULONG)(chosen >> 28), low = (ULONG)(chosen & 0xfffffff);
	for (int round = 0; round < 16; ++round) {
		const int turn = round < 2 || round == 8 || round == 15 ? 1 : 2;
		high = (high << turn | high >> (28 - turn)) & 0xfffffff;
		low = (low << turn | low >> (28 - turn)) & 0xfffffff;
		keys[round] = reordered((ULONGLONG)high << 28 | low, 56, round_choice, 48);
	}
	ULONG left = (ULONG)(block >> 32), right = (ULONG)block;
	for (int round = 0; round < 16; ++round) {
		const ULONG next = left ^ scrambled(right, keys[encrypt ? round : 15 - round]);
		left = right;
		right = next;
	}
	block = reordered((ULONGLONG)right << 32 | left, 64, last_order, 64);
	for (int at = 7; at >= 0; --at, block >>= 8)
		out[at] = (BYTE)block;
}

/* ---- blocks and strings of blocks ---- */

NATIVE(NTSTATUS) SystemFunction001(const BYTE *data, const BYTE *key, BYTE *out)
{
	if (!data || !out)
		return STATUS_UNSUCCESSFUL;
	des(key, data, out, TRUE);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) SystemFunction002(const BYTE *data, const BYTE *key, BYTE *out)
{
	if (!data || !out)
		return STATUS_UNSUCCESSFUL;
	des(key, data, out, FALSE);
	return STATUS_SUCCESS;
}

/* The words every LAN Manager hash encrypts. */
static const BYTE known[] = {'K', 'G', 'S', '!', '@', '#', '$', '%'};

NATIVE(NTSTATUS) SystemFunction003(const BYTE *key, BYTE *out)
{
	if (!out)
		return STATUS_UNSUCCESSFUL;
	des(key, known, out, TRUE);
	return STATUS_SUCCESS;
}

static BOOL short_key(const Bytes *key, BYTE *out)
{
	for (ULONG at = 0; at < 7; ++at)
		out[at] = at < key->Length ? key->Buffer[at] : 0;
	return key->Length != 0;
}

/* The length and a revision go before the data, in a block of their own. */
NATIVE(NTSTATUS) SystemFunction004(const Bytes *in, const Bytes *key, Bytes *out)
{
	BYTE seven[7], block[8];
	const ULONG whole = (in->Length + 7) & ~7u;
	if (!short_key(key, seven))
		return STATUS_INVALID_PARAMETER_2;
	if (out->MaximumLength < whole + 8)
		return STATUS_BUFFER_TOO_SMALL;
	*(ULONG *)block = in->Length;
	*(ULONG *)(block + 4) = 1;
	des(seven, block, out->Buffer, TRUE);
	for (ULONG at = 0; at < whole; at += 8) {
		for (ULONG byte = 0; byte < 8; ++byte)
			block[byte] = at + byte < in->Length ? in->Buffer[at + byte] : 0;
		des(seven, block, out->Buffer + 8 + at, TRUE);
	}
	out->Length = whole + 8;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) SystemFunction005(const Bytes *in, const Bytes *key, Bytes *out)
{
	BYTE seven[7], block[8];
	if (!short_key(key, seven))
		return STATUS_INVALID_PARAMETER_2;
	if (in->Length < 8)
		return STATUS_INVALID_PARAMETER_1;
	des(seven, in->Buffer, block, FALSE);
	const ULONG length = *(ULONG *)block;
	if (*(ULONG *)(block + 4) != 1)
		return STATUS_UNKNOWN_REVISION;
	if (length > out->MaximumLength)
		return STATUS_BUFFER_TOO_SMALL;
	if (length > in->Length - 8)
		return STATUS_INVALID_PARAMETER_1;
	for (ULONG at = 0; at < length; at += 8) {
		des(seven, in->Buffer + 8 + at, block, FALSE);
		for (ULONG byte = 0; byte < 8 && at + byte < length; ++byte)
			out->Buffer[at + byte] = block[byte];
	}
	out->Length = length;
	return STATUS_SUCCESS;
}

/* ---- hashes of passwords ---- */

/* The caller has already put the password in capitals: small letters are taken as they are. */
NATIVE(NTSTATUS) SystemFunction006(const char *password, BYTE *hash)
{
	BYTE keys[14] = {0};
	for (int at = 0; at < 14 && password[at]; ++at)
		keys[at] = password[at];
	des(keys, known, hash, TRUE);
	des(keys + 7, known, hash + 8, TRUE);
	return STATUS_SUCCESS;
}

static void md4(const void *data, ULONG size, BYTE *hash)
{
	Md4 context;
	MD4Init(&context);
	MD4Update(&context, data, size);
	MD4Final(&context);
	for (int at = 0; at < 16; ++at)
		hash[at] = context.digest[at];
}

NATIVE(NTSTATUS) SystemFunction007(const UNICODE_STRING *password, BYTE *hash)
{
	md4(password->Buffer, password->Length, hash);
	return STATUS_SUCCESS;
}

/* The answer to a challenge: the hash and five zeros make three keys. */
NATIVE(NTSTATUS) SystemFunction008(const BYTE *challenge, const BYTE *hash, BYTE *response)
{
	BYTE keys[21] = {0};
	if (!challenge || !hash || !response)
		return STATUS_UNSUCCESSFUL;
	for (int at = 0; at < 16; ++at)
		keys[at] = hash[at];
	for (int part = 0; part < 3; ++part)
		des(keys + 7 * part, challenge, response + 8 * part, TRUE);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) SystemFunction009(const BYTE *challenge, const BYTE *hash, BYTE *response) { return SystemFunction008(challenge, hash, response); }

NATIVE(NTSTATUS) SystemFunction010(void *unused, const BYTE *hash, BYTE *out)
{
	md4(hash, 16, out);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) SystemFunction011(void *unused, const BYTE *hash, BYTE *out) { return SystemFunction010(unused, hash, out); }

/* Two blocks with the two halves of a key, each a byte after the end of the one before. */
static NTSTATUS halves(const BYTE *data, const BYTE *key, BYTE *out, BOOL encrypt)
{
	if (!data || !out)
		return STATUS_UNSUCCESSFUL;
	des(key, data, out, encrypt);
	des(key + 7, data + 8, out + 8, encrypt);
	return STATUS_SUCCESS;
}

#define HASH_PAIR(sealing, opening) \
	NATIVE(NTSTATUS) SystemFunction##sealing(const BYTE *data, const BYTE *key, BYTE *out) { return halves(data, key, out, TRUE); } \
	NATIVE(NTSTATUS) SystemFunction##opening(const BYTE *data, const BYTE *key, BYTE *out) { return halves(data, key, out, FALSE); }

HASH_PAIR(012, 013)
HASH_PAIR(014, 015)
HASH_PAIR(016, 017)
HASH_PAIR(018, 019)
HASH_PAIR(020, 021)
HASH_PAIR(022, 023)

/* The same with the number of an account for the key, repeated. */
static NTSTATUS numbered(const BYTE *data, const BYTE *number, BYTE *out, BOOL encrypt)
{
	BYTE key[14];
	for (int at = 0; at < 14; ++at)
		key[at] = number[at % 4];
	return halves(data, key, out, encrypt);
}

NATIVE(NTSTATUS) SystemFunction024(const BYTE *data, const BYTE *number, BYTE *out) { return numbered(data, number, out, TRUE); }
NATIVE(NTSTATUS) SystemFunction025(const BYTE *data, const BYTE *number, BYTE *out) { return numbered(data, number, out, FALSE); }
NATIVE(NTSTATUS) SystemFunction026(const BYTE *data, const BYTE *number, BYTE *out) { return numbered(data, number, out, TRUE); }
NATIVE(NTSTATUS) SystemFunction027(const BYTE *data, const BYTE *number, BYTE *out) { return numbered(data, number, out, FALSE); }

NATIVE(BOOL) SystemFunction030(const void *one, const void *other) { return RtlCompareMemory(one, other, 16) == 16; }
NATIVE(BOOL) SystemFunction031(const void *one, const void *other) { return SystemFunction030(one, other); }

/* ---- RC4 ---- */

NATIVE(NTSTATUS) SystemFunction032(Bytes *data, const Bytes *key)
{
	BYTE state[256], mixed = 0, at = 0;
	if (!key->Buffer || !key->Length)
		return STATUS_INVALID_PARAMETER_2;
	for (int index = 0; index < 256; ++index)
		state[index] = (BYTE)index;
	for (int index = 0; index < 256; ++index) {
		const BYTE held = state[index];
		mixed += held + key->Buffer[index % key->Length];
		state[index] = state[mixed];
		state[mixed] = held;
	}
	mixed = 0;
	for (ULONG index = 0; index < data->Length; ++index) {
		const BYTE held = state[++at];
		mixed += held;
		state[at] = state[mixed];
		state[mixed] = held;
		data->Buffer[index] ^= state[(BYTE)(state[at] + held)];
	}
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) SystemFunction033(Bytes *data, const Bytes *key) { return SystemFunction032(data, key); }
