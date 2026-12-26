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

static BOOL lay_property(struct layout *to, CRYPT_ATTRIBUTE *attribute, CRYPT_ATTR_BLOB *value, PCCERT_CONTEXT certificate, DWORD property)
{
	struct buffer octets = {0};
	char name[64];
	BYTE *data;
	DWORD size = 0;
	if (!CertGetCertificateContextProperty(certificate, property, NULL, &size) || !(data = crypt_allocate(size + 1)))
		return FALSE;
	const BOOL done = CertGetCertificateContextProperty(certificate, property, data, &size);
	if (done)
		der_put(&octets, DER_OCTETS, data, size);
	crypt_free(data);
	if (!done || octets.failed) {
		buffer_free(&octets);
		return FALSE;
	}
	const DWORD length = wsprintfA(name, PROPERTY_NAMES "%lu", property) + 1;
	void *const text = lay(to, name, length), *const bytes = lay(to, octets.data, octets.size);
	if (to->block) {
		attribute->pszObjId = text;
		attribute->cValue = 1;
		attribute->rgValue = value;
		value->cbData = octets.size;
		value->pbData = bytes;
	}
	buffer_free(&octets);
	return TRUE;
}

static BOOL lay_entry(struct layout *to, PCCERT_CONTEXT certificate, DWORD count, DWORD option_count, const CRYPT_ATTRIBUTE *options)
{
	CTL_ENTRY *const entry = (CTL_ENTRY *)to->block;
	CRYPT_ATTRIBUTE *const attributes = entry ? (CRYPT_ATTRIBUTE *)(entry + 1) : NULL;
	CRYPT_ATTR_BLOB *const values = attributes ? (CRYPT_ATTR_BLOB *)(attributes + count + option_count) : NULL;
	BYTE hash[20];
	DWORD at = 0, size = sizeof hash;
	if (!CertGetCertificateContextProperty(certificate, CERT_SHA1_HASH_PROP_ID, hash, &size))
		return FALSE;
	void *const subject = lay(to, hash, size);
	if (entry) {
		entry->SubjectIdentifier.cbData = size;
		entry->SubjectIdentifier.pbData = subject;
		entry->cAttribute = count + option_count;
		entry->rgAttribute = attributes;
	}
	for (DWORD property = 0; at < count && (property = CertEnumCertificateContextProperties(certificate, property));)
		if (travels(property)) {
			if (!lay_property(to, attributes ? attributes + at : NULL, values ? values + at : NULL, certificate, property))
				return FALSE;
			++at;
		}
	for (DWORD each = 0; each < option_count; ++each) {
		const CRYPT_ATTRIBUTE *const option = &options[each];
		void *const text = lay(to, option->pszObjId, lstrlenA(option->pszObjId) + 1);
		CRYPT_ATTR_BLOB *const own = lay(to, option->rgValue, option->cValue * sizeof *own);
		for (DWORD value = 0; value < option->cValue; ++value) {
			void *const bytes = lay(to, option->rgValue[value].pbData, option->rgValue[value].cbData);
			if (own)
				own[value].pbData = bytes;
		}
		if (attributes) {
			attributes[count + each].pszObjId = text;
			attributes[count + each].cValue = option->cValue;
			attributes[count + each].rgValue = own;
		}
	}
	return TRUE;
}

BOOL WINAPI CertCreateCTLEntryFromCertificateContextProperties(PCCERT_CONTEXT certificate, DWORD option_count, CRYPT_ATTRIBUTE *options, DWORD flags, void *reserved,
	CTL_ENTRY *entry, DWORD *size)
{
	DWORD count = 0;
	if (!certificate || !size)
		return refuse((DWORD)E_INVALIDARG);
	/* A list of a chain also says whose the certificate is. */
	work_out(certificate, CERT_MD5_HASH_PROP_ID);
	if (flags & CTL_ENTRY_FROM_PROP_CHAIN_FLAG) {
		work_out(certificate, CERT_KEY_IDENTIFIER_PROP_ID);
		work_out(certificate, CERT_SUBJECT_NAME_MD5_HASH_PROP_ID);
	}
	for (DWORD property = 0; (property = CertEnumCertificateContextProperties(certificate, property));)
		count += travels(property);
	const DWORD fixed = sizeof *entry + (count + option_count) * sizeof *entry->rgAttribute + count * sizeof *entry->rgAttribute->rgValue;
	struct layout measured = {NULL, fixed, fixed}, made = {(BYTE *)entry, fixed, fixed};
	if (!lay_entry(&measured, certificate, count, option_count, options))
		return FALSE;
	const DWORD room = *size;
	*size = measured.used;
	if (entry && room < measured.used)
		return refuse(ERROR_MORE_DATA);
	if (entry && !lay_entry(&made, certificate, count, option_count, options))
		return FALSE;
	SetLastError(ERROR_SUCCESS);
	return TRUE;
}

/* The number at the end of a property's name; zero for any other attribute. */
static DWORD property_named(const char *name)
{
	static const char prefix[] = PROPERTY_NAMES;
	DWORD number = 0;
	for (DWORD at = 0; at < sizeof prefix - 1; ++at)
		if (name[at] != prefix[at])
			return 0;
	for (name += sizeof prefix - 1; *name >= '0' && *name <= '9' && number < 0x10000; ++name)
		number = number * 10 + (*name - '0');
	return *name ? 0 : number;
}

BOOL WINAPI CertSetCertificateContextPropertiesFromCTLEntry(PCCERT_CONTEXT certificate, CTL_ENTRY *entry, DWORD flags)
{
	BYTE hash[20];
	DWORD size = sizeof hash;
	if (!certificate || !entry || !CertGetCertificateContextProperty(certificate, CERT_SHA1_HASH_PROP_ID, hash, &size))
		return refuse((DWORD)E_INVALIDARG);
	if (entry->SubjectIdentifier.cbData != size || !RtlEqualMemory(entry->SubjectIdentifier.pbData, hash, size))
		return refuse((DWORD)E_INVALIDARG);
	for (DWORD at = 0; at < entry->cAttribute; ++at) {
		const CRYPT_ATTRIBUTE *const attribute = &entry->rgAttribute[at];
		const DWORD property = property_named(attribute->pszObjId);
		struct buffer value = {0};
		struct element octets;
		if (!property)
			continue;
		if (attribute->cValue != 1)
			return refuse((DWORD)E_INVALIDARG);
		struct span from = {attribute->rgValue[0].pbData, attribute->rgValue[0].cbData};
		if (!der_expect(&from, DER_OCTETS, &octets) || !der_octets(&octets, &value))
			return refuse((DWORD)CRYPT_E_ASN1_BADTAG);
		const CRYPT_DATA_BLOB blob = {value.size, value.data};
		const BOOL done = CertSetCertificateContextProperty(certificate, property, flags, &blob);
		buffer_free(&value);
		if (!done)
			return FALSE;
	}
	return TRUE;
}

/* ---- whether a list allows a use ---- */

static BOOL is_past(const FILETIME *time)
{
	FILETIME now;
	GetSystemTimeAsFileTime(&now);
	return (time->dwLowDateTime || time->dwHighDateTime) && CompareFileTime(time, &now) < 0;
}

/* What is wrong with a list for a subject: nobody known signed it, it is out of date, or the subject is not in it. */
static DWORD check_list(PCCTL_CONTEXT list, DWORD encoding, DWORD type, void *subject, DWORD flags, const CTL_VERIFY_USAGE_PARA *how, PCCERT_CONTEXT *signer, DWORD *signer_index,
	DWORD *entry_index)
{
	const DWORD trusted = flags & CERT_VERIFY_TRUSTED_SIGNERS_FLAG ? CMSG_TRUSTED_SIGNER_FLAG : 0;
	if (!CryptMsgGetAndVerifySigner(list->hCryptMsg, how ? how->cSignerStore : 0, how ? how->rghSignerStore : NULL, trusted, signer, signer_index))
		return (DWORD)CRYPT_E_NO_TRUSTED_SIGNER;
	const CTL_ENTRY *const entry = CertFindSubjectInCTL(encoding, type, subject, (PCTL_CONTEXT)list, 0);
	const DWORD error = !(flags & CERT_VERIFY_NO_TIME_CHECK_FLAG) && is_past(&list->pCtlInfo->NextUpdate) ? (DWORD)CRYPT_E_VERIFY_USAGE_OFFLINE :
		!entry ? (DWORD)CRYPT_E_NOT_IN_CTL : ERROR_SUCCESS;
	if (error) {
		CertFreeCertificateContext(*signer);
		*signer = NULL;
	} else {
		*entry_index = (DWORD)(entry - list->pCtlInfo->rgCTLEntry);
	}
	return error;
}

BOOL WINAPI CertVerifyCTLUsage(DWORD encoding, DWORD type, void *subject, CTL_USAGE *usage, DWORD flags, CTL_VERIFY_USAGE_PARA *how, CTL_VERIFY_USAGE_STATUS *status)
{
	const BOOL limited = how && how->cbSize >= sizeof *how;
	CTL_FIND_USAGE_PARA wanted = {sizeof wanted};
	DWORD error = (DWORD)CRYPT_E_NO_VERIFY_USAGE_CHECK, entry = 0, signer_index = 0;
	PCCERT_CONTEXT signer = NULL;
	PCCTL_CONTEXT list = NULL;
	if (usage)
		wanted.SubjectUsage = *usage;
	if (limited)
		wanted.ListIdentifier = how->ListIdentifier;
	for (DWORD store = 0; error && limited && store < how->cCtlStore; ++store)
		while (error && (list = CertFindCTLInStore(how->rghCtlStore[store], encoding, flags & CERT_VERIFY_ALLOW_MORE_USAGE_FLAG ? 0 : CTL_FIND_SAME_USAGE_FLAG, CTL_FIND_USAGE,
			&wanted, list)))
			error = check_list(list, encoding, type, subject, flags, how, &signer, &signer_index, &entry);
	if (status && status->cbSize >= sizeof *status) {
		status->dwError = error;
		status->dwFlags = 0;
		status->dwCtlEntryIndex = entry;
		status->dwSignerIndex = signer_index;
		if (status->ppCtl)
			*status->ppCtl = error ? NULL : CertDuplicateCTLContext(list);
		if (status->ppSigner)
			*status->ppSigner = signer ? CertDuplicateCertificateContext(signer) : NULL;
	}
	if (list)
		CertFreeCTLContext(list);
	if (signer)
		CertFreeCertificateContext(signer);
	return !error || refuse(error);
}
