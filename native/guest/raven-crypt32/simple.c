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
