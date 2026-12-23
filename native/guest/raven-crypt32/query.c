/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

/* The signature inside a signed program, cabinet or installer package, which the runtime finds as it does to check one: its size alone when
 * there is no room for it, and zero for a file without. */
__declspec(dllimport) DWORD WINAPI RavenEmbeddedSignature(const BYTE *file, DWORD size, BYTE *signature, DWORD room);

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}

static BOOL read_file(const WCHAR *path, struct buffer *out)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	LARGE_INTEGER size;
	DWORD read = 0;
	BOOL done;

	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	done = GetFileSizeEx(file, &size) && size.QuadPart < 0x40000000 && (out->data = crypt_allocate((SIZE_T)size.QuadPart + 1)) &&
		ReadFile(file, out->data, size.LowPart, &read, NULL);
	out->size = read;
	CloseHandle(file);
	return done;
}

/* What an object may be, in the order Windows tries. */
struct answer {
	DWORD content, format;
	struct message *message;
	const CERT_CONTEXT *certificate;
};

static struct message *open_signed(const struct buffer *data, DWORD type)
{
	struct message *message = CryptMsgOpenToDecode(PKCS_7_ASN_ENCODING, 0, type, 0, NULL, NULL);

	if (message && !CryptMsgUpdate(message, data->data, data->size, TRUE)) {
		CryptMsgClose(message);
		return NULL;
	}
	return message;
}

static BOOL recognize(const struct buffer *data, DWORD expected, struct answer *out)
{
	CRYPT_DATA_BLOB blob = {data->size, data->data};

	if (expected & CERT_QUERY_CONTENT_FLAG_CERT && (out->certificate = CertCreateCertificateContext(X509_ASN_ENCODING, data->data, data->size))) {
		out->content = CERT_QUERY_CONTENT_CERT;
		return TRUE;
	}
	if (expected & (CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED | CERT_QUERY_CONTENT_FLAG_PKCS7_UNSIGNED) && (out->message = open_signed(data, 0))) {
		out->content = out->message->kind == CMSG_SIGNED ? CERT_QUERY_CONTENT_PKCS7_SIGNED : CERT_QUERY_CONTENT_PKCS7_UNSIGNED;
		if (expected & 1u << out->content)
			return TRUE;
		CryptMsgClose(out->message);
		out->message = NULL;
	}
	if (expected & CERT_QUERY_CONTENT_FLAG_PFX && PFXIsPFXBlob(&blob)) {
		out->content = CERT_QUERY_CONTENT_PFX;
		return TRUE;
	}
	return FALSE;
}

/* A signature in a file is not text, so only the bytes as they are may hold one. */
static BOOL recognize_embedded(const struct buffer *data, DWORD expected, struct answer *out)
{
	struct buffer signature = {0};

	if (!(expected & CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED))
		return FALSE;
	signature.size = RavenEmbeddedSignature(data->data, data->size, NULL, 0);
	if (signature.size && (signature.data = crypt_allocate(signature.size))) {
		RavenEmbeddedSignature(data->data, data->size, signature.data, signature.size);
		out->message = open_signed(&signature, 0);
		out->content = CERT_QUERY_CONTENT_PKCS7_SIGNED_EMBED;
		buffer_free(&signature);
	}
	return out->message != NULL;
}
