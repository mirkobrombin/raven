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

static BOOL recognize_text(const struct buffer *data, DWORD expected, struct answer *out)
{
	struct buffer bytes = {0};
	BOOL done = FALSE;

	if (CryptStringToBinaryA((LPCSTR)data->data, data->size, CRYPT_STRING_BASE64_ANY, NULL, &bytes.size, NULL, NULL) && bytes.size &&
		(bytes.data = crypt_allocate(bytes.size)) &&
		CryptStringToBinaryA((LPCSTR)data->data, data->size, CRYPT_STRING_BASE64_ANY, bytes.data, &bytes.size, NULL, NULL))
		done = recognize(&bytes, expected, out);
	buffer_free(&bytes);
	return done;
}

static HCERTSTORE answer_store(const struct answer *answer)
{
	const HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
	DWORD at;

	if (store && answer->certificate)
		CertAddCertificateContextToStore(store, answer->certificate, CERT_STORE_ADD_ALWAYS, NULL);
	for (at = 0; store && answer->message && at < answer->message->certificates.count; ++at)
		CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, answer->message->certificates.at[at].data, answer->message->certificates.at[at].size,
			CERT_STORE_ADD_ALWAYS, NULL);
	return store;
}

BOOL WINAPI CryptQueryObject(DWORD kind, const void *object, DWORD contents, DWORD formats, DWORD flags, DWORD *encoding, DWORD *content, DWORD *format,
	HCERTSTORE *store, HCRYPTMSG *message, const void **context)
{
	struct buffer data = {0};
	struct answer answer = {0, CERT_QUERY_FORMAT_BINARY};
	BOOL done = FALSE;

	if (encoding)
		*encoding = 0;
	if (content)
		*content = 0;
	if (format)
		*format = 0;
	if (store)
		*store = NULL;
	if (message)
		*message = NULL;
	if (context)
		*context = NULL;
	if (!object || (kind != CERT_QUERY_OBJECT_FILE && kind != CERT_QUERY_OBJECT_BLOB)) {
		SetLastError((DWORD)E_INVALIDARG);
		return FALSE;
	}
	if (kind == CERT_QUERY_OBJECT_BLOB)
		buffer_put(&data, ((const CERT_BLOB *)object)->pbData, ((const CERT_BLOB *)object)->cbData);
	else if (!read_file(object, &data)) {
		buffer_free(&data);
		return FALSE;
	}
	if (data.size && formats & CERT_QUERY_FORMAT_FLAG_BINARY)
		done = recognize(&data, contents, &answer) || recognize_embedded(&data, contents, &answer);
	if (!done && data.size && formats & CERT_QUERY_FORMAT_FLAG_BASE64_ENCODED && (done = recognize_text(&data, contents, &answer)))
		answer.format = CERT_QUERY_FORMAT_BASE64_ENCODED;
	buffer_free(&data);
	if (!done) {
		SetLastError((DWORD)CRYPT_E_NO_MATCH);
		return FALSE;
	}
	if (encoding)
		*encoding = answer.message ? PKCS_7_ASN_ENCODING | X509_ASN_ENCODING : X509_ASN_ENCODING;
	if (content)
		*content = answer.content;
	if (format)
		*format = answer.format;
	if (store && answer.content != CERT_QUERY_CONTENT_PFX)
		*store = answer_store(&answer);
	if (message)
		*message = answer.message;
	else if (answer.message)
		CryptMsgClose(answer.message);
	if (context)
		*context = answer.certificate;
	else if (answer.certificate)
		CertFreeCertificateContext(answer.certificate);
	return TRUE;
}

/* Finds the certificate of a signer in the message and the given stores and, unless only that is asked, checks the signature with it. */
BOOL WINAPI CryptMsgGetAndVerifySigner(HCRYPTMSG handle, DWORD count, HCERTSTORE *stores, DWORD flags, PCCERT_CONTEXT *signer, DWORD *index)
{
	struct message *message = handle;
	const struct answer own = {0, 0, message, NULL};
	const HCERTSTORE carried = message ? answer_store(&own) : NULL;
	const CERT_CONTEXT *certificate = NULL;
	DWORD at = flags & CMSG_USE_SIGNER_INDEX_FLAG && index ? *index : 0, store, size;
	BOOL verified = FALSE;

	if (signer)
		*signer = NULL;
	if (!message || !message->final || message->kind != CMSG_SIGNED) {
		if (carried)
			CertCloseStore(carried, 0);
		SetLastError((DWORD)CRYPT_E_INVALID_MSG_TYPE);
		return FALSE;
	}
	for (; at < message->signers.count; ++at) {
		CERT_INFO *info = NULL;
		if (message_parameter(message, CMSG_SIGNER_CERT_INFO_PARAM, at, NULL, &size) && (info = crypt_allocate(size)) &&
			message_parameter(message, CMSG_SIGNER_CERT_INFO_PARAM, at, info, &size)) {
			if (!(flags & CMSG_TRUSTED_SIGNER_FLAG))
				certificate = CertGetSubjectCertificateFromStore(carried, X509_ASN_ENCODING, info);
			for (store = 0; !certificate && store < count; ++store)
				certificate = CertGetSubjectCertificateFromStore(stores[store], X509_ASN_ENCODING, info);
		}
		crypt_free(info);
		if (certificate || flags & CMSG_USE_SIGNER_INDEX_FLAG)
			break;
	}
	CertCloseStore(carried, 0);
	if (!certificate) {
		SetLastError((DWORD)CRYPT_E_NO_TRUSTED_SIGNER);
		return FALSE;
	}
	verified = flags & CMSG_SIGNER_ONLY_FLAG || verify_signer(message, at, &certificate->pCertInfo->SubjectPublicKeyInfo);
	if (verified && index)
		*index = at;
	if (verified && signer)
		*signer = certificate;
	else
		CertFreeCertificateContext(certificate);
	return verified;
}
