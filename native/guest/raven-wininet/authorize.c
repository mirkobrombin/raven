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

static WCHAR *answer_digest(struct handle *request, const WCHAR *challenge, const WCHAR *user, const WCHAR *password)
{
	WCHAR *realm = parameter(challenge, L"realm"), *nonce = parameter(challenge, L"nonce"), *opaque = parameter(challenge, L"opaque");
	WCHAR *quality = parameter(challenge, L"qop"), *algorithm = parameter(challenge, L"algorithm");
	WCHAR first[33], second[33], answer[33], own[17];
	struct text text = {0};
	BYTE random[8];
	BOOL done = realm && nonce && !BCryptGenRandom(NULL, random, sizeof random, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	for (DWORD index = 0; index < sizeof random; ++index) {
		own[index * 2] = hexadecimal[random[index] >> 4];
		own[index * 2 + 1] = hexadecimal[random[index] & 15];
	}
	own[16] = 0;
	if (algorithm && lstrcmpiW(algorithm, L"MD5") && lstrcmpiW(algorithm, L"MD5-sess"))
		done = FALSE;
	if (done) {
		const WCHAR *const who[] = {user, realm, password}, *const what[] = {request->verb, request->path};
		done = digest(first, who, 3) && digest(second, what, 2);
	}
	if (done && algorithm && !lstrcmpiW(algorithm, L"MD5-sess")) {
		const WCHAR *const session[] = {first, nonce, own};
		done = digest(first, session, 3);
	}
	if (done) {
		const WCHAR *const plain[] = {first, nonce, second}, *const protected[] = {first, nonce, L"00000001", own, L"auth", second};
		done = quality ? digest(answer, protected, 6) : digest(answer, plain, 3);
	}
	if (done) {
		add_text(&text, L"Digest ");
		add_quoted(&text, L"username", user);
		add_quoted(&text, L", realm", realm);
		add_quoted(&text, L", nonce", nonce);
		add_quoted(&text, L", uri", request->path);
		add_quoted(&text, L", response", answer);
		if (algorithm) {
			add_text(&text, L", algorithm=");
			add_text(&text, algorithm);
		}
		if (quality) {
			add_text(&text, L", qop=auth, nc=00000001");
			add_quoted(&text, L", cnonce", own);
		}
		if (opaque)
			add_quoted(&text, L", opaque", opaque);
	}
	give_back(realm);
	give_back(nonce);
	give_back(opaque);
	give_back(quality);
	give_back(algorithm);
	return text.data;
}

/* The value of the header that answers a challenge, or null for a scheme that is not served here. */
WCHAR *authorization(struct handle *request, const WCHAR *challenge, const WCHAR *user, const WCHAR *password)
{
	if (!user)
		return NULL;
	if (!password)
		password = L"";
	if (starts_with(challenge, L"Digest"))
		return answer_digest(request, challenge + 6, user, password);
	if (starts_with(challenge, L"Basic")) {
		struct text pair = {0}, value = {0};
		char *plain;
		WCHAR *coded;
		add_text(&pair, user);
		add_text(&pair, L":");
		add_text(&pair, password);
		plain = narrow(pair.data);
		coded = plain ? encode_base64((BYTE *)plain, lstrlenA(plain)) : NULL;
		if (coded) {
			add_text(&value, L"Basic ");
			add_text(&value, coded);
		}
		give_back(pair.data);
		give_back(plain);
		give_back(coded);
		return value.data;
	}
	return NULL;
}
