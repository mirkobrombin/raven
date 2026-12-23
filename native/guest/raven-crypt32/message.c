/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

HCRYPTMSG WINAPI CryptMsgOpenToDecode(DWORD encoding, DWORD flags, DWORD type, HCRYPTPROV_LEGACY provider, PCERT_INFO recipient, PCMSG_STREAM_INFO stream)
{
	struct message *message;

	if (GET_CMSG_ENCODING_TYPE(encoding) != PKCS_7_ASN_ENCODING) {
		SetLastError(E_INVALIDARG);
		return NULL;
	}
	message = crypt_allocate(sizeof *message);
	if (!message)
		return NULL;
	message->references = 1;
	message->encoding = encoding;
	message->flags = flags;
	message->asked = type;
	message->provider = provider;
	if (stream) {
		message->streaming = TRUE;
		message->stream = *stream;
	}
	return message;
}

HCRYPTMSG WINAPI CryptMsgDuplicate(HCRYPTMSG handle)
{
	if (handle)
		InterlockedIncrement(&((struct message *)handle)->references);
	return handle;
}

BOOL WINAPI CryptMsgClose(HCRYPTMSG handle)
{
	struct message *message = handle;

	if (!message || InterlockedDecrement(&message->references))
		return TRUE;
	if (message->provider && message->flags & CMSG_CRYPT_RELEASE_CONTEXT_FLAG)
		CryptReleaseContext(message->provider, 0);
	items_free(&message->signers);
	items_free(&message->certificates);
	items_free(&message->revocations);
	items_free(&message->recipients);
	buffer_free(&message->input);
	buffer_free(&message->content);
	buffer_free(&message->algorithm);
	buffer_free(&message->digest);
	buffer_free(&message->attributes);
	writer_free(message->writer);
	crypt_free(message);
	return TRUE;
}

/* A program that takes the content as a stream gets it once it is all here and, when it was encrypted, once it is not any more. */
static BOOL stream_content(struct message *message)
{
	if (!message->streaming || !message->content_done || message->encrypted)
		return TRUE;
	return message->stream.pfnStreamOutput(message->stream.pvArg, message->content.data, message->content.size, TRUE);
}

/* A detached message comes first and what it is about after it, each in as many pieces as the program likes. */
BOOL WINAPI CryptMsgUpdate(HCRYPTMSG handle, const BYTE *data, DWORD size, BOOL final)
{
	struct message *message = handle;

	if (message->writing)
		return write_update(message, data, size, final);
	if (message->content_done)
		return refuse((DWORD)CRYPT_E_MSG_ERROR);
	if (message->final) {
		buffer_put(&message->content, data, size);
		if (message->content.failed)
			return FALSE;
		message->content_done = final;
		return !final || stream_content(message);
	}
	if (!final && !message->streaming && !(message->flags & CMSG_DETACHED_FLAG))
		return refuse((DWORD)CRYPT_E_MSG_ERROR);
	buffer_put(&message->input, data, size);
	if (message->input.failed)
		return FALSE;
	if (!final)
		return TRUE;
	if (!read_message(message))
		return FALSE;
	message->final = TRUE;
	message->content_done = message->content_given || !(message->flags & CMSG_DETACHED_FLAG);
	buffer_free(&message->input);
	return stream_content(message);
}

BOOL WINAPI CryptMsgGetParam(HCRYPTMSG handle, DWORD parameter, DWORD index, void *data, DWORD *size)
{
	struct message *message = handle;

	if (!message)
		return refuse(ERROR_INVALID_PARAMETER);
	if (message->writing && message->final && (parameter == CMSG_CONTENT_PARAM || parameter == CMSG_BARE_CONTENT_PARAM)) {
		struct buffer whole = {0};
		BOOL done;
		if (message->streaming)
			return refuse((DWORD)E_INVALIDARG);
		if (message->kind == CMSG_SIGNED)
			done = write_signed(message, parameter == CMSG_BARE_CONTENT_PARAM || message->flags & CMSG_BARE_CONTENT_FLAG, &whole);
		else if ((done = !message->input.failed))
			return give_bytes(data, size, message->input.data, message->input.size);
		done = done && give_bytes(data, size, whole.data, whole.size);
		buffer_free(&whole);
		return done;
	}
	/* Until the message is complete its type is all there is to know. */
	if (!message->final) {
		if (parameter == CMSG_TYPE_PARAM && (message->writing || message->asked))
			return give_bytes(data, size, message->writing ? &message->kind : &message->asked, sizeof(DWORD));
		return refuse((DWORD)CRYPT_E_INVALID_MSG_TYPE);
	}
	return message_parameter(message, parameter, index, data, size);
}

static BOOL verify_with_certificate(struct message *message, const CERT_INFO *info)
{
	struct signer_parts signer;
	DWORD at;

	for (at = 0; at < message->signers.count; ++at)
		if (read_signer((struct span){message->signers.at[at].data, message->signers.at[at].size}, &signer) && signer.issuer.size &&
			same_certificate(info, signer.issuer, signer.serial))
			return verify_signer(message, at, &info->SubjectPublicKeyInfo);
	return refuse((DWORD)CRYPT_E_SIGNER_NOT_FOUND);
}

static BOOL verify_extended(struct message *message, const CMSG_CTRL_VERIFY_SIGNATURE_EX_PARA *how)
{
	if (how->cbSize != sizeof *how)
		return refuse((DWORD)E_INVALIDARG);
	switch (how->dwSignerType) {
	case CMSG_VERIFY_SIGNER_PUBKEY: return verify_signer(message, how->dwSignerIndex, how->pvSigner);
	case CMSG_VERIFY_SIGNER_CERT:
		return verify_signer(message, how->dwSignerIndex, &((const CERT_CONTEXT *)how->pvSigner)->pCertInfo->SubjectPublicKeyInfo);
	case CMSG_VERIFY_SIGNER_CHAIN:
		return verify_signer(message, how->dwSignerIndex,
			&((const CERT_CHAIN_CONTEXT *)how->pvSigner)->rgpChain[0]->rgpElement[0]->pCertContext->pCertInfo->SubjectPublicKeyInfo);
	}
	return refuse((DWORD)E_INVALIDARG);
}

static BOOL verify_digest(struct message *message)
{
	BYTE digest[LARGEST_HASH];
	DWORD size = sizeof digest;

	if (!message_parameter(message, CMSG_COMPUTED_HASH_PARAM, 0, digest, &size))
		return FALSE;
	return (size == message->digest.size && !memcmp(digest, message->digest.data, size)) || refuse((DWORD)CRYPT_E_HASH_VALUE);
}

static BOOL decrypt(struct message *message, const CMSG_CTRL_DECRYPT_PARA *how)
{
	struct recipient_parts recipient;

	if (!message->encrypted)
		return refuse((DWORD)CRYPT_E_ALREADY_DECRYPTED);
	if (how->dwRecipientIndex >= message->recipients.count)
		return refuse((DWORD)CRYPT_E_INVALID_INDEX);
	if (!read_recipient((struct span){message->recipients.at[how->dwRecipientIndex].data, message->recipients.at[how->dwRecipientIndex].size}, &recipient) ||
		!decrypt_content(message, how, &recipient))
		return FALSE;
	message->encrypted = FALSE;
	message->recipient = how->dwRecipientIndex;
	return stream_content(message);
}

/* Puts a signer back together with other attributes that are not signed. */
static BOOL replace_signer(struct message *message, DWORD index, const struct buffer *attributes)
{
	struct buffer *signer = &message->signers.at[index], changed = {0};
	struct span from = {signer->data, signer->size};
	struct signer_parts parts;
	struct element all;
	DWORD start, kept;

	if (!read_signer(from, &parts) || !der_next(&from, &all))
		return FALSE;
	kept = (DWORD)(parts.signature.data + parts.signature.size - all.content.data);
	start = der_open(&changed, DER_SEQUENCE);
	buffer_put(&changed, all.content.data, kept);
	if (attributes->size)
		der_put(&changed, 0xa1, attributes->data, attributes->size);
	der_close(&changed, start);
	if (changed.failed || attributes->failed) {
		buffer_free(&changed);
		return FALSE;
	}
	buffer_free(signer);
	*signer = changed;
	return TRUE;
}

/* Adds an encoded attribute to those of a signer that are not signed, or takes the one at a place out. */
static BOOL change_attributes(struct message *message, DWORD index, const CRYPT_DATA_BLOB *added, DWORD removed)
{
	struct signer_parts signer;
	struct element all, attribute;
	struct buffer attributes = {0};
	BOOL found = FALSE, done;
	DWORD at = 0;

	if (index >= message->signers.count)
		return refuse((DWORD)CRYPT_E_INVALID_INDEX);
	if (!read_signer((struct span){message->signers.at[index].data, message->signers.at[index].size}, &signer))
		return FALSE;
	if (!signer.other_attributes.size || !der_next(&signer.other_attributes, &all))
		all.content.size = 0;
	for (; der_next(&all.content, &attribute); ++at) {
		if (!added && at == removed)
			found = TRUE;
		else
			buffer_put(&attributes, attribute.whole.data, attribute.whole.size);
	}
	if (added) {
		buffer_put(&attributes, added->pbData, added->cbData);
	} else if (!found) {
		buffer_free(&attributes);
		return refuse((DWORD)CRYPT_E_INVALID_INDEX);
	}
	done = replace_signer(message, index, &attributes);
	buffer_free(&attributes);
	return done;
}
