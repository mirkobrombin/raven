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

static struct message *read_whole(DWORD encoding, DWORD flags, DWORD type, const BYTE *data, DWORD size)
{
	struct message *message = CryptMsgOpenToDecode(encoding, flags, type, 0, NULL, NULL);

	if (message && !CryptMsgUpdate(message, data, size, TRUE)) {
		CryptMsgClose(message);
		return NULL;
	}
	return message;
}

static BOOL feed(struct message *message, DWORD count, const BYTE *const *parts, const DWORD *sizes)
{
	DWORD at;

	for (at = 0; at < count; ++at)
		if (!CryptMsgUpdate(message, parts[at], sizes[at], at + 1 == count))
			return FALSE;
	return count || CryptMsgUpdate(message, NULL, 0, TRUE);
}

/* Several parts of content that is not detached, as one: a message takes its content in one piece. */
static BOOL feed_joined(struct message *message, DWORD count, const BYTE *const *parts, const DWORD *sizes)
{
	struct buffer whole = {0};
	BOOL done;
	DWORD at;

	for (at = 0; at < count; ++at)
		buffer_put(&whole, parts[at], sizes[at]);
	done = !whole.failed && CryptMsgUpdate(message, whole.data, whole.size, TRUE);
	buffer_free(&whole);
	return done;
}

BOOL WINAPI CryptSignMessage(PCRYPT_SIGN_MESSAGE_PARA how, BOOL detached, DWORD count, const BYTE *parts[], DWORD sizes[], BYTE *out, DWORD *out_size)
{
	CMSG_SIGNER_ENCODE_INFO signer = {sizeof signer};
	CMSG_SIGNED_ENCODE_INFO info = {sizeof info};
	struct private_key key;
	struct message *message = NULL;
	CERT_BLOB *blobs = NULL;
	BOOL done = FALSE, release = FALSE;
	DWORD flags = detached ? CMSG_DETACHED_FLAG : 0, at;

	if (how->cbSize < FIELD_OFFSET(CRYPT_SIGN_MESSAGE_PARA, HashEncryptionAlgorithm) ||
		GET_CMSG_ENCODING_TYPE(how->dwMsgEncodingType) != PKCS_7_ASN_ENCODING) {
		*out_size = 0;
		return refuse((DWORD)E_INVALIDARG);
	}
	if (!detached && count != 1)
		return refuse((DWORD)E_INVALIDARG);
	if (how->pSigningCert) {
		if (!certificate_key(how->pSigningCert, &key, &release))
			return FALSE;
		signer.pCertInfo = how->pSigningCert->pCertInfo;
		signer.hCryptProv = key.handle;
		signer.dwKeySpec = key.use;
		signer.HashAlgorithm = how->HashAlgorithm;
		signer.cAuthAttr = how->cAuthAttr;
		signer.rgAuthAttr = how->rgAuthAttr;
		signer.cUnauthAttr = how->cUnauthAttr;
		signer.rgUnauthAttr = how->rgUnauthAttr;
		if (how->cbSize >= sizeof *how)
			signer.HashEncryptionAlgorithm = how->HashEncryptionAlgorithm;
		info.cSigners = 1;
		info.rgSigners = &signer;
	}
	blobs = crypt_allocate((how->cMsgCert + how->cMsgCrl + 1) * sizeof *blobs);
	if (blobs) {
		for (at = 0; at < how->cMsgCert; ++at)
			blobs[at] = (CERT_BLOB){how->rgpMsgCert[at]->cbCertEncoded, how->rgpMsgCert[at]->pbCertEncoded};
		for (at = 0; at < how->cMsgCrl; ++at)
			blobs[how->cMsgCert + at] = (CERT_BLOB){how->rgpMsgCrl[at]->cbCrlEncoded, how->rgpMsgCrl[at]->pbCrlEncoded};
		info.cCertEncoded = how->cMsgCert;
		info.rgCertEncoded = blobs;
		info.cCrlEncoded = how->cMsgCrl;
		info.rgCrlEncoded = blobs + how->cMsgCert;
		if (how->dwFlags & CRYPT_MESSAGE_BARE_CONTENT_OUT_FLAG)
			flags |= CMSG_BARE_CONTENT_FLAG;
		message = CryptMsgOpenToEncode(how->dwMsgEncodingType, flags, CMSG_SIGNED, &info, NULL, NULL);
	}
	done = message && feed(message, count, parts, sizes) && CryptMsgGetParam(message, CMSG_CONTENT_PARAM, 0, out, out_size);
	/* The two numbers of an elliptic curve signature may each take a byte more the next time. */
	if (done && !out && how->pSigningCert && !lstrcmpA(signer.pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId, szOID_ECC_PUBLIC_KEY))
		*out_size += 16;
	if (message)
		CryptMsgClose(message);
	if (release)
		release_key(&key);
	crypt_free(blobs);
	return done;
}

/* A store of the certificates a message carries. */
static HCERTSTORE message_store(struct message *message)
{
	const HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
	DWORD at;

	for (at = 0; store && at < message->certificates.count; ++at)
		CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, message->certificates.at[at].data, message->certificates.at[at].size,
			CERT_STORE_ADD_ALWAYS, NULL);
	return store;
}

PCCERT_CONTEXT WINAPI CertGetSubjectCertificateFromStore(HCERTSTORE store, DWORD encoding, PCERT_INFO wanted)
{
	const CERT_CONTEXT *found = NULL;
	struct buffer serial = {0};
	struct span from;
	struct element number;

	if (!wanted) {
		SetLastError((DWORD)E_INVALIDARG);
		return NULL;
	}
	der_put_integer(&serial, &wanted->SerialNumber);
	from = (struct span){serial.data, serial.size};
	if (der_next(&from, &number))
		while ((found = CertEnumCertificatesInStore(store, found)))
			if (same_certificate(found->pCertInfo, (struct span){wanted->Issuer.pbData, wanted->Issuer.cbData}, number.content))
				break;
	buffer_free(&serial);
	if (!found)
		SetLastError((DWORD)CRYPT_E_NOT_FOUND);
	return found;
}

/* Finds the certificate of a signer, through the program's own function when it has one, and checks the signature with it. */
static BOOL check_signer(struct message *message, const CRYPT_VERIFY_MESSAGE_PARA *how, DWORD index, const CERT_CONTEXT **out)
{
	const CERT_CONTEXT *certificate = NULL;
	CERT_INFO *info;
	HCERTSTORE store;
	DWORD size = 0;
	BOOL done = FALSE;

	if (index >= message->signers.count)
		return refuse((DWORD)CRYPT_E_NO_SIGNER);
	if (!message_parameter(message, CMSG_SIGNER_CERT_INFO_PARAM, index, NULL, &size) || !(info = crypt_allocate(size)))
		return FALSE;
	store = message_store(message);
	if (store && message_parameter(message, CMSG_SIGNER_CERT_INFO_PARAM, index, info, &size)) {
		certificate = how->pfnGetSignerCertificate
			? how->pfnGetSignerCertificate(how->pvGetArg, how->dwMsgAndCertEncodingType, info, store)
			: CertGetSubjectCertificateFromStore(store, X509_ASN_ENCODING, info);
		if (certificate)
			done = verify_signer(message, index, &certificate->pCertInfo->SubjectPublicKeyInfo);
		else
			SetLastError((DWORD)CRYPT_E_SIGNER_NOT_FOUND);
	}
	crypt_free(info);
	if (done && out)
		*out = certificate;
	else if (certificate)
		CertFreeCertificateContext(certificate);
	if (store) {
		const DWORD error = GetLastError();
		CertCloseStore(store, 0);
		SetLastError(error);
	}
	return done;
}

static BOOL verify_parameters(const CRYPT_VERIFY_MESSAGE_PARA *how)
{
	return (how && how->cbSize >= sizeof *how && GET_CMSG_ENCODING_TYPE(how->dwMsgAndCertEncodingType) == PKCS_7_ASN_ENCODING) ||
		refuse((DWORD)E_INVALIDARG);
}

BOOL WINAPI CryptVerifyMessageSignature(PCRYPT_VERIFY_MESSAGE_PARA how, DWORD index, const BYTE *data, DWORD size, BYTE *out, DWORD *out_size, PCCERT_CONTEXT *certificate)
{
	struct message *message;
	BOOL done = FALSE;

	if (certificate)
		*certificate = NULL;
	if (!verify_parameters(how) || !(message = read_whole(how->dwMsgAndCertEncodingType, 0, 0, data, size))) {
		if (out_size)
			*out_size = 0;
		return FALSE;
	}
	if (message->kind != CMSG_SIGNED)
		refuse((DWORD)CRYPT_E_UNEXPECTED_MSG_TYPE);
	else
		done = (!out_size || give_bytes(out, out_size, message->content.data, message->content.size)) &&
			/* Asked only how long the content is, there is no need to find the signer. */
			((out_size && !out && !certificate) || check_signer(message, how, index, certificate));
	CryptMsgClose(message);
	return done;
}

BOOL WINAPI CryptVerifyDetachedMessageSignature(PCRYPT_VERIFY_MESSAGE_PARA how, DWORD index, const BYTE *data, DWORD size, DWORD count, const BYTE *parts[],
	DWORD sizes[], PCCERT_CONTEXT *certificate)
{
	struct message *message;
	BOOL done;

	if (certificate)
		*certificate = NULL;
	if (!verify_parameters(how) || !(message = read_whole(how->dwMsgAndCertEncodingType, CMSG_DETACHED_FLAG, 0, data, size)))
		return FALSE;
	if (message->kind != CMSG_SIGNED)
		done = refuse((DWORD)CRYPT_E_UNEXPECTED_MSG_TYPE);
	else
		done = (message->content_done || feed(message, count, parts, sizes)) && check_signer(message, how, index, certificate);
	CryptMsgClose(message);
	return done;
}

LONG WINAPI CryptGetMessageSignerCount(DWORD encoding, const BYTE *data, DWORD size)
{
	struct message *message = read_whole(encoding, 0, 0, data, size);
	LONG count = -1;

	if (message && message->kind == CMSG_SIGNED)
		count = (LONG)message->signers.count;
	else if (message)
		refuse((DWORD)CRYPT_E_UNEXPECTED_MSG_TYPE);
	if (message)
		CryptMsgClose(message);
	return count;
}

HCERTSTORE WINAPI CryptGetMessageCertificates(DWORD encoding, HCRYPTPROV_LEGACY provider, DWORD flags, const BYTE *data, DWORD size)
{
	struct message *message = read_whole(encoding, 0, 0, data, size);
	HCERTSTORE store = NULL;

	if (message) {
		store = message_store(message);
		CryptMsgClose(message);
	}
	return store;
}

BOOL WINAPI CryptEncryptMessage(PCRYPT_ENCRYPT_MESSAGE_PARA how, DWORD count, PCCERT_CONTEXT recipients[], const BYTE *data, DWORD size, BYTE *out, DWORD *out_size)
{
	CMSG_ENVELOPED_ENCODE_INFO info = {sizeof info};
	CERT_INFO **infos;
	struct message *message;
	BOOL done;
	DWORD at;

	if (how->cbSize < FIELD_OFFSET(CRYPT_ENCRYPT_MESSAGE_PARA, dwFlags) || !(infos = crypt_allocate((count + 1) * sizeof *infos))) {
		*out_size = 0;
		return refuse((DWORD)E_INVALIDARG);
	}
	for (at = 0; at < count; ++at)
		infos[at] = recipients[at]->pCertInfo;
	info.ContentEncryptionAlgorithm = how->ContentEncryptionAlgorithm;
	info.cRecipients = count;
	info.rgpRecipients = infos;
	message = CryptMsgOpenToEncode(how->dwMsgEncodingType,
		how->cbSize > FIELD_OFFSET(CRYPT_ENCRYPT_MESSAGE_PARA, dwFlags) && how->dwFlags & CRYPT_MESSAGE_BARE_CONTENT_OUT_FLAG ? CMSG_BARE_CONTENT_FLAG : 0,
		CMSG_ENVELOPED, &info, NULL, NULL);
	done = message && CryptMsgUpdate(message, data, size, TRUE) && CryptMsgGetParam(message, CMSG_CONTENT_PARAM, 0, out, out_size);
	if (message)
		CryptMsgClose(message);
	crypt_free(infos);
	return done;
}

/* Decrypts with the first recipient's key that one of the stores has. */
BOOL WINAPI CryptDecryptMessage(PCRYPT_DECRYPT_MESSAGE_PARA how, const BYTE *data, DWORD size, BYTE *out, DWORD *out_size, PCCERT_CONTEXT *used)
{
	struct message *message;
	struct recipient_parts recipient;
	const CERT_CONTEXT *certificate = NULL;
	BOOL done = FALSE, release;
	DWORD at, store;

	if (used)
		*used = NULL;
	if (how->cbSize < sizeof *how)
		return refuse((DWORD)E_INVALIDARG);
	message = read_whole(how->dwMsgAndCertEncodingType, 0, 0, data, size);
	if (!message)
		return FALSE;
	if (message->kind != CMSG_ENVELOPED) {
		CryptMsgClose(message);
		return refuse((DWORD)CRYPT_E_UNEXPECTED_MSG_TYPE);
	}
	SetLastError((DWORD)CRYPT_E_NO_DECRYPT_CERT);
	for (at = 0; !done && at < message->recipients.count; ++at) {
		if (!read_recipient((struct span){message->recipients.at[at].data, message->recipients.at[at].size}, &recipient) || !recipient.issuer.size)
			continue;
		for (store = 0; !done && store < how->cCertStore; ++store) {
			certificate = NULL;
			while (!done && (certificate = CertEnumCertificatesInStore(how->rghCertStore[store], certificate))) {
				CMSG_CTRL_DECRYPT_PARA decrypt = {sizeof decrypt};
				struct private_key key;
				if (!same_certificate(certificate->pCertInfo, recipient.issuer, recipient.serial) || !certificate_key(certificate, &key, &release))
					continue;
				decrypt.hCryptProv = key.handle;
				decrypt.dwKeySpec = key.use;
				decrypt.dwRecipientIndex = at;
				done = CryptMsgControl(message, 0, CMSG_CTRL_DECRYPT, &decrypt);
				if (release)
					release_key(&key);
				if (done)
					break;
			}
		}
	}
	if (done) {
		done = !out_size || give_bytes(out, out_size, message->content.data, message->content.size);
		if (done && used)
			*used = certificate;
		else
			CertFreeCertificateContext(certificate);
	}
	CryptMsgClose(message);
	return done;
}

BOOL WINAPI CryptHashMessage(PCRYPT_HASH_MESSAGE_PARA how, BOOL detached, DWORD count, const BYTE *parts[], DWORD sizes[], BYTE *out, DWORD *out_size, BYTE *digest,
	DWORD *digest_size)
{
	CMSG_HASHED_ENCODE_INFO info = {sizeof info};
	struct message *message;
	BOOL done;

	if (how->cbSize != sizeof *how || (!detached && count > 1))
		return refuse((DWORD)E_INVALIDARG);
	info.HashAlgorithm = how->HashAlgorithm;
	message = CryptMsgOpenToEncode(how->dwMsgEncodingType, detached ? CMSG_DETACHED_FLAG : 0, CMSG_HASHED, &info, NULL, NULL);
	done = message && feed_joined(message, count, parts, sizes) && (!out_size || CryptMsgGetParam(message, CMSG_CONTENT_PARAM, 0, out, out_size)) &&
		(!digest_size || CryptMsgGetParam(message, CMSG_COMPUTED_HASH_PARAM, 0, digest, digest_size));
	if (message)
		CryptMsgClose(message);
	return done;
}

static BOOL check_digest(struct message *message, BYTE *digest, DWORD *digest_size)
{
	if (message->kind != CMSG_HASHED)
		return refuse((DWORD)CRYPT_E_UNEXPECTED_MSG_TYPE);
	return CryptMsgControl(message, 0, CMSG_CTRL_VERIFY_HASH, NULL) &&
		(!digest_size || CryptMsgGetParam(message, CMSG_COMPUTED_HASH_PARAM, 0, digest, digest_size));
}

BOOL WINAPI CryptVerifyMessageHash(PCRYPT_HASH_MESSAGE_PARA how, BYTE *data, DWORD size, BYTE *out, DWORD *out_size, BYTE *digest, DWORD *digest_size)
{
	struct message *message = read_whole(how->dwMsgEncodingType, 0, 0, data, size);
	BOOL done;

	if (!message)
		return FALSE;
	done = check_digest(message, digest, digest_size) && (!out_size || give_bytes(out, out_size, message->content.data, message->content.size));
	CryptMsgClose(message);
	return done;
}

BOOL WINAPI CryptVerifyDetachedMessageHash(PCRYPT_HASH_MESSAGE_PARA how, BYTE *data, DWORD size, DWORD count, const BYTE *parts[], DWORD sizes[], BYTE *digest,
	DWORD *digest_size)
{
	struct message *message = read_whole(how->dwMsgEncodingType, CMSG_DETACHED_FLAG, 0, data, size);
	BOOL done;

	if (!message)
		return FALSE;
	done = (message->content_done || feed(message, count, parts, sizes)) && check_digest(message, digest, digest_size);
	CryptMsgClose(message);
	return done;
}
