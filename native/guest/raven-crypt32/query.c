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
	/* One element alone, of the kind CERT_STORE_*_CONTEXT says, or a whole store. */
	DWORD kind;
	const void *context;
	HCERTSTORE store;
};

/* The kinds of elements a store holds: what each is called alone and as a store writes it, and the calls for it. */
static const struct element_kind {
	DWORD content, written;
	const void *(WINAPI *create)(DWORD, const BYTE *, DWORD);
	BOOL (WINAPI *add)(HCERTSTORE, const void *, DWORD, const void **);
	BOOL (WINAPI *release)(const void *);
} element_kinds[] = {
	{0},
	[CERT_STORE_CERTIFICATE_CONTEXT] = {CERT_QUERY_CONTENT_CERT, CERT_QUERY_CONTENT_SERIALIZED_CERT, (void *)CertCreateCertificateContext,
		(void *)CertAddCertificateContextToStore, (void *)CertFreeCertificateContext},
	[CERT_STORE_CRL_CONTEXT] = {CERT_QUERY_CONTENT_CRL, CERT_QUERY_CONTENT_SERIALIZED_CRL, (void *)CertCreateCRLContext, (void *)CertAddCRLContextToStore,
		(void *)CertFreeCRLContext},
	[CERT_STORE_CTL_CONTEXT] = {CERT_QUERY_CONTENT_CTL, CERT_QUERY_CONTENT_SERIALIZED_CTL, (void *)CertCreateCTLContext, (void *)CertAddCTLContextToStore,
		(void *)CertFreeCTLContext},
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

	for (out->kind = CERT_STORE_CERTIFICATE_CONTEXT; out->kind < ARRAYSIZE(element_kinds); ++out->kind)
		if (expected & 1u << element_kinds[out->kind].content &&
			(out->context = element_kinds[out->kind].create(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, data->data, data->size))) {
			out->content = element_kinds[out->kind].content;
			return TRUE;
		}
	if (expected & CERT_QUERY_CONTENT_FLAG_SERIALIZED_STORE && (out->store = CertOpenStore(CERT_STORE_PROV_SERIALIZED, 0, 0, 0, &blob))) {
		out->content = CERT_QUERY_CONTENT_SERIALIZED_STORE;
		return TRUE;
	}
	if (CertAddSerializedElementToStore(NULL, data->data, data->size, CERT_STORE_ADD_ALWAYS, 0, CERT_STORE_ALL_CONTEXT_FLAG, &out->kind, &out->context)) {
		out->content = element_kinds[out->kind].written;
		if (expected & 1u << out->content)
			return TRUE;
		element_kinds[out->kind].release(out->context);
	}
	out->context = NULL;
	if (expected & (CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED | CERT_QUERY_CONTENT_FLAG_PKCS7_UNSIGNED) && (out->message = open_signed(data, 0))) {
		out->content = out->message->kind == CMSG_SIGNED ? CERT_QUERY_CONTENT_PKCS7_SIGNED : CERT_QUERY_CONTENT_PKCS7_UNSIGNED;
		/* A trust list is a kind of its own. */
		if (!lstrcmpA(out->message->inner, szOID_CTL))
			out->content = 0;
		if (out->content && expected & 1u << out->content)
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

/* A signature in a file is not text, so only the bytes as they are may hold one. The file of a trust list is its own signature. */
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
	} else if ((out->message = open_signed(data, 0))) {
		out->content = CERT_QUERY_CONTENT_PKCS7_SIGNED_EMBED;
		if (out->message->kind != CMSG_SIGNED || lstrcmpA(out->message->inner, szOID_CTL)) {
			CryptMsgClose(out->message);
			out->message = NULL;
		}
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
	const HCERTSTORE store = answer->store ? CertDuplicateStore(answer->store) : CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
	DWORD at;

	if (store && answer->context)
		element_kinds[answer->kind].add(store, answer->context, CERT_STORE_ADD_ALWAYS, NULL);
	for (at = 0; store && answer->message && at < answer->message->certificates.count; ++at)
		CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, answer->message->certificates.at[at].data, answer->message->certificates.at[at].size,
			CERT_STORE_ADD_ALWAYS, NULL);
	for (at = 0; store && answer->message && at < answer->message->revocations.count; ++at)
		CertAddEncodedCRLToStore(store, X509_ASN_ENCODING, answer->message->revocations.at[at].data, answer->message->revocations.at[at].size, CERT_STORE_ADD_ALWAYS, NULL);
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
		*encoding = answer.message || answer.store || (answer.context && answer.kind == CERT_STORE_CTL_CONTEXT) ? PKCS_7_ASN_ENCODING | X509_ASN_ENCODING : X509_ASN_ENCODING;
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
		*context = answer.context;
	else if (answer.context)
		element_kinds[answer.kind].release(answer.context);
	if (answer.store)
		CertCloseStore(answer.store, 0);
	return TRUE;
}

/* Finds the certificate of a signer in the message and the given stores and, unless only that is asked, checks the signature with it. */
BOOL WINAPI CryptMsgGetAndVerifySigner(HCRYPTMSG handle, DWORD count, HCERTSTORE *stores, DWORD flags, PCCERT_CONTEXT *signer, DWORD *index)
{
	struct message *message = handle;
	const struct answer own = {.message = message};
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
