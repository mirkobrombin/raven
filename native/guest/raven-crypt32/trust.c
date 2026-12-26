/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

/* Trust lists: writing and signing them, an entry that carries a certificate's properties, and whether a list in some stores allows a
 * subject to be used for a purpose. The host keeps the contexts and the stores. */

#define PROPERTY_NAMES "1.3.6.1.4.1.311.10.11."

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* ---- writing ---- */

BOOL WINAPI CryptMsgSignCTL(DWORD encoding, BYTE *content, DWORD size, CMSG_SIGNED_ENCODE_INFO *signers, DWORD flags, BYTE *encoded, DWORD *encoded_size)
{
	if (flags || !encoded_size || !signers)
		return refuse((DWORD)E_INVALIDARG);
	const HCRYPTMSG message = CryptMsgOpenToEncode(encoding, 0, CMSG_SIGNED, signers, szOID_CTL, NULL);
	if (!message)
		return FALSE;
	const BOOL done = CryptMsgUpdate(message, content, size, TRUE) && CryptMsgGetParam(message, CMSG_CONTENT_PARAM, 0, encoded, encoded_size);
	const DWORD error = done ? ERROR_SUCCESS : GetLastError();
	CryptMsgClose(message);
	SetLastError(error);
	return done;
}

/* A list for quick searches has one more extension in front, whose value the encoder fills in; it begins with whether the subjects are
 * hashes, by whose first bytes the entries are then spread. */
BOOL WINAPI CryptMsgEncodeAndSignCTL(DWORD encoding, CTL_INFO *info, CMSG_SIGNED_ENCODE_INFO *signers, DWORD flags, BYTE *encoded, DWORD *size)
{
	DWORD layout = flags & CMSG_ENCODE_HASHED_SUBJECT_IDENTIFIER_FLAG ? SORTED_CTL_EXT_HASHED_SUBJECT_IDENTIFIER_FLAG : 0, content_size = 0;
	CTL_INFO sorted = *info;
	CERT_EXTENSION *extensions = NULL;
	BYTE *content = NULL;
	LPCSTR kind = PKCS_CTL;
	if (flags & CMSG_ENCODE_SORTED_CTL_FLAG) {
		if (!(extensions = crypt_allocate((info->cExtension + 1) * sizeof *extensions)))
			return FALSE;
		extensions[0].pszObjId = szOID_SORTED_CTL;
		extensions[0].Value.cbData = sizeof layout;
		extensions[0].Value.pbData = (BYTE *)&layout;
		CopyMemory(extensions + 1, info->rgExtension, info->cExtension * sizeof *extensions);
		sorted.cExtension = info->cExtension + 1;
		sorted.rgExtension = extensions;
		kind = PKCS_SORTED_CTL;
	}
	const BOOL done = CryptEncodeObject(X509_ASN_ENCODING, kind, &sorted, NULL, &content_size) && (content = crypt_allocate(content_size)) &&
		CryptEncodeObject(X509_ASN_ENCODING, kind, &sorted, content, &content_size) && CryptMsgSignCTL(encoding, content, content_size, signers, 0, encoded, size);
	crypt_free(content);
	crypt_free(extensions);
	return done;
}

/* ---- an entry about a certificate ---- */

/* Handles mean nothing outside the process, the provider of a key is a structure with addresses, and the hash is the entry's subject. */
static BOOL travels(DWORD property)
{
	switch (property) {
	case CERT_KEY_PROV_HANDLE_PROP_ID:
	case CERT_KEY_PROV_INFO_PROP_ID:
	case CERT_SHA1_HASH_PROP_ID:
	case CERT_KEY_CONTEXT_PROP_ID:
	case CERT_KEY_SPEC_PROP_ID:
	case CERT_NCRYPT_KEY_HANDLE_PROP_ID:
	case CERT_ACCESS_STATE_PROP_ID: return FALSE;
	default: return TRUE;
	}
}

static BOOL work_out(PCCERT_CONTEXT certificate, DWORD property)
{
	DWORD size = 0;
	return CertGetCertificateContextProperty(certificate, property, NULL, &size);
}

/* An entry is laid out in one block: the structure, its attributes and their values, and then the bytes of them all. Without a block only
 * the size is worked out. */
struct layout {
	BYTE *block;
	DWORD fixed, used;
};

static void *lay(struct layout *to, const void *data, DWORD size)
{
	BYTE *const at = to->block ? to->block + to->used : NULL;
	if (at)
		CopyMemory(at, data, size);
	to->used += (size + 7) & ~7;
	return at;
}
