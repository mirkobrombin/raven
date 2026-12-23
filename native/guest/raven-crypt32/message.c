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
