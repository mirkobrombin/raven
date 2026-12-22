/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"
#include <bcrypt.h>

/* The credentials a server asks for in a 401 or 407 answer: Basic, which sends them as they are, and Digest, which proves them. */

static const char hexadecimal[] = "0123456789abcdef";

static WCHAR *encode_base64(const BYTE *data, DWORD size)
{
	static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	WCHAR *out = take(((size + 2) / 3 * 4 + 1) * sizeof(WCHAR)), *at = out;
	if (!out)
		return NULL;
	for (DWORD index = 0; index < size; index += 3) {
		const DWORD left = size - index;
		const DWORD group = data[index] << 16 | (left > 1 ? data[index + 1] << 8 : 0) | (left > 2 ? data[index + 2] : 0);
		*at++ = letters[group >> 18];
		*at++ = letters[group >> 12 & 63];
		*at++ = left > 1 ? letters[group >> 6 & 63] : L'=';
		*at++ = left > 2 ? letters[group & 63] : L'=';
	}
	return out;
}

/* The digest of texts joined with colons, in hexadecimal. */
static BOOL digest(WCHAR out[33], const WCHAR *const *parts, DWORD count)
{
	BCRYPT_ALG_HANDLE algorithm = NULL;
	BCRYPT_HASH_HANDLE hash = NULL;
	BYTE sum[16];
	BOOL done;
	if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_MD5_ALGORITHM, NULL, 0))
		return FALSE;
	done = !BCryptCreateHash(algorithm, &hash, NULL, 0, NULL, 0, 0);
	for (DWORD index = 0; done && index < count; ++index) {
		char *text = narrow(parts[index]);
		done = text && (!index || !BCryptHashData(hash, (BYTE *)":", 1, 0)) && !BCryptHashData(hash, (BYTE *)text, lstrlenA(text), 0);
		give_back(text);
	}
	done = done && !BCryptFinishHash(hash, sum, sizeof sum, 0);
	if (hash)
		BCryptDestroyHash(hash);
	BCryptCloseAlgorithmProvider(algorithm, 0);
	for (DWORD index = 0; done && index < sizeof sum; ++index) {
		out[index * 2] = hexadecimal[sum[index] >> 4];
		out[index * 2 + 1] = hexadecimal[sum[index] & 15];
	}
	out[32] = 0;
	return done;
}

/* A parameter of a challenge, without its quotes. */
static WCHAR *parameter(const WCHAR *challenge, const WCHAR *name)
{
	const int length = lstrlenW(name);
	for (const WCHAR *at = challenge; *at; ++at) {
		if (*at == L'"') {
			for (++at; *at && *at != L'"'; ++at)
				;
			if (!*at)
				break;
			continue;
		}
		if ((at == challenge || at[-1] == L' ' || at[-1] == L',') && starts_with(at, name) && at[length] == L'=') {
			const WCHAR *value = at + length + 1, *end;
			if (*value == L'"') {
				for (end = ++value; *end && *end != L'"'; ++end)
					;
			} else {
				for (end = value; *end && *end != L',' && *end != L' '; ++end)
					;
			}
			return copy_part(value, end - value);
		}
	}
	return NULL;
}

static void add_quoted(struct text *text, const WCHAR *name, const WCHAR *value)
{
	add_text(text, name);
	add_text(text, L"=\"");
	add_text(text, value);
	add_text(text, L"\"");
}
