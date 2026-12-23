/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

/* A signer as the program described it, encoded already but for what depends on the content. */
struct pending_signer {
	struct buffer identity, hash_algorithm, signature_algorithm, attributes, other_attributes;
	struct private_key key;
	BOOL by_key, with_attributes;
};

/* A recipient's identity and public key, for which the content's key is encrypted. */
struct pending_recipient {
	struct buffer identity, key_algorithm;
	BCRYPT_KEY_HANDLE key;
	BOOL by_key;
};

struct writer {
	struct pending_signer *signers;
	struct pending_recipient *recipients;
	DWORD signer_count, recipient_count;
	BOOL release;
};

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* A number that comes with its last byte first. */
void der_put_integer(struct buffer *to, const CRYPT_INTEGER_BLOB *number)
{
	const DWORD start = der_open(to, DER_INTEGER);
	DWORD at;

	for (at = number->cbData; at; --at)
		buffer_put(to, number->pbData + at - 1, 1);
	der_close(to, start);
}

void der_put_attributes(struct buffer *to, const CRYPT_ATTRIBUTE *attributes, DWORD count)
{
	DWORD at, value, start, values, sorted;

	for (at = 0; at < count; ++at) {
		start = der_open(to, DER_SEQUENCE);
		der_put_oid(to, attributes[at].pszObjId);
		values = der_open(to, DER_SET);
		sorted = to->size;
		for (value = 0; value < attributes[at].cValue; ++value)
			buffer_put(to, attributes[at].rgValue[value].pbData, attributes[at].rgValue[value].cbData);
		der_sort_set(to, sorted);
		der_close(to, values);
		der_close(to, start);
	}
}

/* The identity of a certificate, by its issuer and serial number or by its key's identifier; whether it is the latter. */
static BOOL put_identity(struct buffer *to, const CERT_INFO *info, const CERT_ID *id)
{
	const CERT_NAME_BLOB *issuer = &info->Issuer;
	const CRYPT_INTEGER_BLOB *serial = &info->SerialNumber;
	DWORD start;

	if (id && id->dwIdChoice == CERT_ID_KEY_IDENTIFIER) {
		der_put(to, 0x80, id->KeyId.pbData, id->KeyId.cbData);
		return TRUE;
	}
	if (id && id->dwIdChoice == CERT_ID_ISSUER_SERIAL_NUMBER) {
		issuer = &id->IssuerSerialNumber.Issuer;
		serial = &id->IssuerSerialNumber.SerialNumber;
	}
	start = der_open(to, DER_SEQUENCE);
	buffer_put(to, issuer->pbData, issuer->cbData);
	der_put_integer(to, serial);
	der_close(to, start);
	return FALSE;
}

static void put_signature_algorithm(struct buffer *to, const char *oid, const CRYPT_ALGORITHM_IDENTIFIER *hash)
{
	static const char *const pairs[][2] = {{szOID_OIWSEC_sha1, szOID_ECDSA_SHA1}, {szOID_NIST_sha256, szOID_ECDSA_SHA256},
		{szOID_NIST_sha384, szOID_ECDSA_SHA384}, {szOID_NIST_sha512, szOID_ECDSA_SHA512}};
	CRYPT_ALGORITHM_IDENTIFIER algorithm = {(LPSTR)oid};
	DWORD start, at;

	if (lstrcmpA(oid, szOID_ECC_PUBLIC_KEY)) {
		der_put_algorithm(to, &algorithm);
		return;
	}
	/* The elliptic curve signatures name the digest themselves, and have no parameters at all. */
	start = der_open(to, DER_SEQUENCE);
	for (at = 0; at < ARRAYSIZE(pairs); ++at)
		if (!lstrcmpA(hash->pszObjId, pairs[at][0]))
			der_put_oid(to, pairs[at][1]);
	der_close(to, start);
}

static BOOL prepare_signer(struct pending_signer *out, const CMSG_SIGNER_ENCODE_INFO *from)
{
	const BOOL whole = from->cbSize >= sizeof *from;

	if (from->cbSize < FIELD_OFFSET(CMSG_SIGNER_ENCODE_INFO, SignerId))
		return refuse((DWORD)E_INVALIDARG);
	if (!hash_name(from->HashAlgorithm.pszObjId))
		return refuse((DWORD)CRYPT_E_UNKNOWN_ALGO);
	out->key.handle = from->hCryptProv;
	out->key.use = from->dwKeySpec;
	out->by_key = put_identity(&out->identity, from->pCertInfo, whole ? &from->SignerId : NULL);
	der_put_algorithm(&out->hash_algorithm, &from->HashAlgorithm);
	if (whole && from->HashEncryptionAlgorithm.pszObjId)
		der_put_algorithm(&out->signature_algorithm, &from->HashEncryptionAlgorithm);
	else
		put_signature_algorithm(&out->signature_algorithm, from->pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId, &from->HashAlgorithm);
	out->with_attributes = from->cAuthAttr != 0;
	der_put_attributes(&out->attributes, from->rgAuthAttr, from->cAuthAttr);
	der_put_attributes(&out->other_attributes, from->rgUnauthAttr, from->cUnauthAttr);
	return !out->identity.failed && !out->hash_algorithm.failed && !out->signature_algorithm.failed && !out->attributes.failed &&
		!out->other_attributes.failed;
}

static BOOL prepare_signed(struct message *message, const CMSG_SIGNED_ENCODE_INFO *from)
{
	struct writer *writer = message->writer;
	const BYTE *signer = (const BYTE *)from->rgSigners;
	DWORD at;

	if (from->cbSize < FIELD_OFFSET(CMSG_SIGNED_ENCODE_INFO, cAttrCertEncoded))
		return refuse((DWORD)E_INVALIDARG);
	writer->signers = crypt_allocate((from->cSigners + 1) * sizeof *writer->signers);
	if (!writer->signers)
		return FALSE;
	/* The description of a signer grew over time: each says how large it is. */
	for (at = 0; at < from->cSigners; ++at, signer += ((const CMSG_SIGNER_ENCODE_INFO *)signer)->cbSize) {
		++writer->signer_count;
		if (!prepare_signer(&writer->signers[at], (const CMSG_SIGNER_ENCODE_INFO *)signer))
			return FALSE;
	}
	for (at = 0; at < from->cCertEncoded; ++at)
		if (!items_add(&message->certificates, from->rgCertEncoded[at].pbData, from->rgCertEncoded[at].cbData))
			return FALSE;
	for (at = 0; at < from->cCrlEncoded; ++at)
		if (!items_add(&message->revocations, from->rgCrlEncoded[at].pbData, from->rgCrlEncoded[at].cbData))
			return FALSE;
	return TRUE;
}

static BOOL prepare_recipient(struct pending_recipient *out, const CERT_INFO *info, const CERT_ID *id, const CERT_PUBLIC_KEY_INFO *key)
{
	const CRYPT_ALGORITHM_IDENTIFIER algorithm = {szOID_RSA_RSA};

	if (lstrcmpA(key->Algorithm.pszObjId, szOID_RSA_RSA))
		return refuse((DWORD)CRYPT_E_UNKNOWN_ALGO);
	out->by_key = put_identity(&out->identity, info, id);
	der_put_algorithm(&out->key_algorithm, &algorithm);
	return !out->identity.failed && !out->key_algorithm.failed &&
		CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING, (CERT_PUBLIC_KEY_INFO *)key, 0, NULL, &out->key);
}

static BOOL prepare_enveloped(struct message *message, const CMSG_ENVELOPED_ENCODE_INFO *from)
{
	static const CERT_INFO nobody;
	struct writer *writer = message->writer;
	const BOOL whole = from->cbSize >= sizeof *from;
	const DWORD count = from->cRecipients;
	DWORD at;

	if (from->cbSize < FIELD_OFFSET(CMSG_ENVELOPED_ENCODE_INFO, rgCmsRecipients))
		return refuse((DWORD)E_INVALIDARG);
	der_put_algorithm(&message->algorithm, &from->ContentEncryptionAlgorithm);
	if (whole)
		der_put_attributes(&message->attributes, from->rgUnprotectedAttr, from->cUnprotectedAttr);
	writer->recipients = crypt_allocate((count + 1) * sizeof *writer->recipients);
	if (!writer->recipients)
		return FALSE;
	for (at = 0; at < count; ++at) {
		++writer->recipient_count;
		if (from->rgpRecipients) {
			if (!prepare_recipient(&writer->recipients[at], from->rgpRecipients[at], NULL, &from->rgpRecipients[at]->SubjectPublicKeyInfo))
				return FALSE;
		} else if (whole && from->rgCmsRecipients && from->rgCmsRecipients[at].dwRecipientChoice == CMSG_KEY_TRANS_RECIPIENT) {
			const CMSG_KEY_TRANS_RECIPIENT_ENCODE_INFO *recipient = from->rgCmsRecipients[at].pKeyTrans;
			const CERT_PUBLIC_KEY_INFO key = {recipient->KeyEncryptionAlgorithm, recipient->RecipientPublicKey};
			if (!prepare_recipient(&writer->recipients[at], &nobody, &recipient->RecipientId, &key))
				return FALSE;
		} else {
			return refuse((DWORD)CRYPT_E_UNKNOWN_ALGO);
		}
	}
	return !message->algorithm.failed && !message->attributes.failed;
}

void writer_free(struct writer *writer)
{
	DWORD at;

	if (!writer)
		return;
	for (at = 0; at < writer->signer_count; ++at) {
		struct pending_signer *signer = &writer->signers[at];
		buffer_free(&signer->identity);
		buffer_free(&signer->hash_algorithm);
		buffer_free(&signer->signature_algorithm);
		buffer_free(&signer->attributes);
		buffer_free(&signer->other_attributes);
		if (writer->release && signer->key.use != CERT_NCRYPT_KEY_SPEC)
			CryptReleaseContext(signer->key.handle, 0);
	}
	for (at = 0; at < writer->recipient_count; ++at) {
		buffer_free(&writer->recipients[at].identity);
		buffer_free(&writer->recipients[at].key_algorithm);
		if (writer->recipients[at].key)
			BCryptDestroyKey(writer->recipients[at].key);
	}
	crypt_free(writer->signers);
	crypt_free(writer->recipients);
	crypt_free(writer);
}

HCRYPTMSG WINAPI CryptMsgOpenToEncode(DWORD encoding, DWORD flags, DWORD type, void const *info, LPSTR inner, PCMSG_STREAM_INFO stream)
{
	struct message *message = CryptMsgOpenToDecode(encoding, flags & ~CMSG_CRYPT_RELEASE_CONTEXT_FLAG, type, 0, NULL, stream);
	BOOL done = FALSE;

	if (!message)
		return NULL;
	message->writing = TRUE;
	message->kind = type;
	message->writer = crypt_allocate(sizeof *message->writer);
	message->structured = inner && lstrcmpA(inner, szOID_RSA_data) && !(flags & CMSG_CMS_ENCAPSULATED_CONTENT_FLAG);
	lstrcpynA(message->inner, inner ? inner : szOID_RSA_data, sizeof message->inner);
	if (message->writer)
		switch (type) {
		case CMSG_DATA:
			done = !info || refuse((DWORD)E_INVALIDARG);
			break;
		case CMSG_SIGNED:
			done = prepare_signed(message, info);
			break;
		case CMSG_ENVELOPED:
			done = prepare_enveloped(message, info);
			break;
		case CMSG_HASHED:
			der_put_algorithm(&message->algorithm, &((const CMSG_HASHED_ENCODE_INFO *)info)->HashAlgorithm);
			done = !message->algorithm.failed;
			break;
		default:
			refuse((DWORD)CRYPT_E_INVALID_MSG_TYPE);
		}
	if (done) {
		message->writer->release = (flags & CMSG_CRYPT_RELEASE_CONTEXT_FLAG) != 0;
		return message;
	}
	/* The program keeps its keys when the message cannot be opened. */
	CryptMsgClose(message);
	return NULL;
}

/* The inner ContentInfo, without the content when the message is detached from it. */
static void put_content(struct message *message, struct buffer *out)
{
	const DWORD info = der_open(out, DER_SEQUENCE);
	DWORD wrapped;

	der_put_oid(out, message->inner);
	if (!(message->flags & CMSG_DETACHED_FLAG) && (message->content.size || !message->structured)) {
		wrapped = der_open(out, 0xa0);
		if (message->structured)
			buffer_put(out, message->content.data, message->content.size);
		else
			der_put(out, DER_OCTETS, message->content.data, message->content.size);
		der_close(out, wrapped);
	}
	der_close(out, info);
}

static void put_items(struct buffer *out, BYTE tag, const struct items *items)
{
	const DWORD start = der_open(out, tag);
	DWORD at, first = out->size;

	for (at = 0; at < items->count; ++at)
		buffer_put(out, items->at[at].data, items->at[at].size);
	der_sort_set(out, first);
	der_close(out, start);
}

/* The digests of the signers, each once. */
static BOOL put_digests(struct message *message, struct buffer *out)
{
	struct items seen = {0};
	struct signer_parts signer;
	BOOL done = TRUE;
	DWORD at, other;

	for (at = 0; done && at < message->signers.count; ++at) {
		done = read_signer((struct span){message->signers.at[at].data, message->signers.at[at].size}, &signer);
		for (other = 0; done && other < seen.count; ++other)
			if (seen.at[other].size == signer.hash_algorithm.size && !memcmp(seen.at[other].data, signer.hash_algorithm.data, signer.hash_algorithm.size))
				break;
		if (done && other == seen.count)
			done = items_add(&seen, signer.hash_algorithm.data, signer.hash_algorithm.size);
	}
	put_items(out, DER_SET, &seen);
	items_free(&seen);
	return done;
}

/* Starts the outer ContentInfo; returns where its two elements start. */
static void open_message(struct buffer *out, const char *oid, DWORD starts[2])
{
	starts[0] = der_open(out, DER_SEQUENCE);
	der_put_oid(out, oid);
	starts[1] = der_open(out, 0xa0);
}

static void close_message(struct buffer *out, const DWORD starts[2])
{
	der_close(out, starts[1]);
	der_close(out, starts[0]);
}

/* Writes a signed message out of its parts, as SignedData alone or in a ContentInfo. */
BOOL write_signed(struct message *message, BOOL bare, struct buffer *out)
{
	DWORD outer[2] = {0}, start;

	if (!bare)
		open_message(out, szOID_RSA_signedData, outer);
	start = der_open(out, DER_SEQUENCE);
	der_put_number(out, message->version);
	if (!put_digests(message, out))
		return FALSE;
	put_content(message, out);
	if (message->certificates.count)
		put_items(out, 0xa0, &message->certificates);
	if (message->revocations.count)
		put_items(out, 0xa1, &message->revocations);
	put_items(out, DER_SET, &message->signers);
	der_close(out, start);
	if (!bare)
		close_message(out, outer);
	return !out->failed;
}

/* The attributes every signer with signed attributes has: the content's type and its digest. */
static void put_own_attributes(struct buffer *to, const char *inner, const BYTE *digest, DWORD size)
{
	DWORD start = der_open(to, DER_SEQUENCE), values;

	der_put_oid(to, szOID_RSA_contentType);
	values = der_open(to, DER_SET);
	der_put_oid(to, inner);
	der_close(to, values);
	der_close(to, start);
	start = der_open(to, DER_SEQUENCE);
	der_put_oid(to, szOID_RSA_messageDigest);
	values = der_open(to, DER_SET);
	der_put(to, DER_OCTETS, digest, size);
	der_close(to, values);
	der_close(to, start);
}

static BOOL sign(struct message *message, struct pending_signer *signer)
{
	const struct span content = digested_content(message);
	struct buffer attributes = {0}, whole = {0}, signature = {0};
	struct span parameters;
	CRYPT_ALGORITHM_IDENTIFIER algorithm;
	BYTE digest[LARGEST_HASH];
	char hash[LONGEST_OID], oid[LONGEST_OID];
	DWORD size, start;
	BOOL done;

	if (!read_algorithm((struct span){signer->hash_algorithm.data, signer->hash_algorithm.size}, hash, sizeof hash, &parameters) ||
		!read_algorithm((struct span){signer->signature_algorithm.data, signer->signature_algorithm.size}, oid, sizeof oid, &parameters) ||
		!(size = hash_bytes(hash_name(hash), &content, 1, digest)))
		return FALSE;
	/* Content that is not plain data needs its type among the signed attributes. */
	if (signer->with_attributes || lstrcmpA(message->inner, szOID_RSA_data) || message->flags & CMSG_AUTHENTICATED_ATTRIBUTES_FLAG) {
		struct span all;
		start = der_open(&attributes, DER_SET);
		put_own_attributes(&attributes, message->inner, digest, size);
		buffer_put(&attributes, signer->attributes.data, signer->attributes.size);
		der_sort_set(&attributes, start);
		der_close(&attributes, start);
		all = (struct span){attributes.data, attributes.size};
		if (attributes.failed || !(size = hash_bytes(hash_name(hash), &all, 1, digest))) {
			buffer_free(&attributes);
			return FALSE;
		}
		*attributes.data = 0xa0;
	}
	algorithm.pszObjId = oid;
	algorithm.Parameters.cbData = parameters.size;
	algorithm.Parameters.pbData = (BYTE *)parameters.data;
	done = sign_digest(&signer->key, &algorithm, hash_name(hash), digest, size, &signature);
	if (done) {
		start = der_open(&whole, DER_SEQUENCE);
		der_put_number(&whole, signer->by_key ? 3 : 1);
		buffer_put(&whole, signer->identity.data, signer->identity.size);
		buffer_put(&whole, signer->hash_algorithm.data, signer->hash_algorithm.size);
		buffer_put(&whole, attributes.data, attributes.size);
		buffer_put(&whole, signer->signature_algorithm.data, signer->signature_algorithm.size);
		der_put(&whole, DER_OCTETS, signature.data, signature.size);
		if (signer->other_attributes.size)
			der_put(&whole, 0xa1, signer->other_attributes.data, signer->other_attributes.size);
		der_close(&whole, start);
		done = !whole.failed && items_add(&message->signers, whole.data, whole.size);
	}
	buffer_free(&attributes);
	buffer_free(&signature);
	buffer_free(&whole);
	return done;
}

static BOOL finish_signed(struct message *message)
{
	DWORD at;

	message->version = lstrcmpA(message->inner, szOID_RSA_data) && !message->structured ? 3 : 1;
	for (at = 0; at < message->writer->signer_count; ++at) {
		if (message->writer->signers[at].by_key)
			message->version = 3;
		if (!sign(message, &message->writer->signers[at]))
			return FALSE;
	}
	return TRUE;
}

static BOOL finish_hashed(struct message *message)
{
	const struct span content = digested_content(message);
	struct buffer *out = &message->input;
	struct span parameters;
	BYTE digest[LARGEST_HASH];
	char oid[LONGEST_OID];
	DWORD outer[2] = {0}, start, size;

	if (!read_algorithm((struct span){message->algorithm.data, message->algorithm.size}, oid, sizeof oid, &parameters) ||
		!(size = hash_bytes(hash_name(oid), &content, 1, digest)))
		return FALSE;
	message->version = message->structured || !lstrcmpA(message->inner, szOID_RSA_data) ? 0 : 2;
	if (!(message->flags & CMSG_BARE_CONTENT_FLAG))
		open_message(out, szOID_RSA_digestedData, outer);
	start = der_open(out, DER_SEQUENCE);
	der_put_number(out, message->version);
	buffer_put(out, message->algorithm.data, message->algorithm.size);
	put_content(message, out);
	der_put(out, DER_OCTETS, digest, size);
	der_close(out, start);
	if (!(message->flags & CMSG_BARE_CONTENT_FLAG))
		close_message(out, outer);
	buffer_put(&message->digest, digest, size);
	return !out->failed && !message->digest.failed;
}

/* Encrypts the content's key for one recipient. */
static BOOL put_recipient(struct buffer *out, struct pending_recipient *recipient, struct span key)
{
	const DWORD start = der_open(out, DER_SEQUENCE);
	DWORD size = 0;
	BYTE *bytes = NULL;
	BOOL done;

	der_put_number(out, recipient->by_key ? 2 : 0);
	buffer_put(out, recipient->identity.data, recipient->identity.size);
	buffer_put(out, recipient->key_algorithm.data, recipient->key_algorithm.size);
	done = !BCryptEncrypt(recipient->key, (BYTE *)key.data, key.size, NULL, NULL, 0, NULL, 0, &size, BCRYPT_PAD_PKCS1) && (bytes = crypt_allocate(size)) &&
		!BCryptEncrypt(recipient->key, (BYTE *)key.data, key.size, NULL, NULL, 0, bytes, size, &size, BCRYPT_PAD_PKCS1);
	if (done)
		der_put(out, DER_OCTETS, bytes, size);
	else
		SetLastError((DWORD)NTE_FAIL);
	crypt_free(bytes);
	der_close(out, start);
	return done;
}

static BOOL finish_enveloped(struct message *message)
{
	const struct writer *writer = message->writer;
	struct buffer *out = &message->input, key = {0}, algorithm = {0}, content = {0}, recipient = {0};
	DWORD outer[2] = {0}, start, part, at;
	BOOL done = encrypt_content(message, &key, &algorithm, &content);

	message->version = message->attributes.size ? 2 : 0;
	for (at = 0; done && at < writer->recipient_count; ++at) {
		if (writer->recipients[at].by_key)
			message->version = 2;
		done = put_recipient(&recipient, &writer->recipients[at], (struct span){key.data, key.size}) && !recipient.failed &&
			items_add(&message->recipients, recipient.data, recipient.size);
		buffer_free(&recipient);
	}
	if (done) {
		if (!(message->flags & CMSG_BARE_CONTENT_FLAG))
			open_message(out, szOID_RSA_envelopedData, outer);
		start = der_open(out, DER_SEQUENCE);
		der_put_number(out, message->version);
		put_items(out, DER_SET, &message->recipients);
		part = der_open(out, DER_SEQUENCE);
		der_put_oid(out, message->inner);
		buffer_put(out, algorithm.data, algorithm.size);
		der_put(out, 0x80, content.data, content.size);
		der_close(out, part);
		if (message->attributes.size)
			der_put(out, 0xa1, message->attributes.data, message->attributes.size);
		der_close(out, start);
		if (!(message->flags & CMSG_BARE_CONTENT_FLAG))
			close_message(out, outer);
	}
	if (key.size)
		SecureZeroMemory(key.data, key.size);
	buffer_free(&key);
	buffer_free(&algorithm);
	buffer_free(&content);
	return done && !out->failed;
}

/* Takes the next piece of the content; the last one makes the message. */
BOOL write_update(struct message *message, const BYTE *data, DWORD size, BOOL final)
{
	struct buffer whole = {0};
	BOOL done;

	if (message->final)
		return refuse((DWORD)CRYPT_E_MSG_ERROR);
	if (!final && !message->streaming && !(message->flags & CMSG_DETACHED_FLAG))
		return refuse((DWORD)CRYPT_E_MSG_ERROR);
	buffer_put(&message->content, data, size);
	if (message->content.failed)
		return FALSE;
	if (!final)
		return TRUE;
	switch (message->kind) {
	case CMSG_SIGNED:
		done = finish_signed(message);
		break;
	case CMSG_ENVELOPED:
		done = finish_enveloped(message);
		break;
	case CMSG_HASHED:
		done = finish_hashed(message);
		break;
	default:
		der_put(&message->input, DER_OCTETS, message->content.data, message->content.size);
		done = !message->input.failed;
	}
	if (!done)
		return FALSE;
	message->final = message->content_done = TRUE;
	if (!message->streaming)
		return TRUE;
	if (message->kind != CMSG_SIGNED)
		return message->stream.pfnStreamOutput(message->stream.pvArg, message->input.data, message->input.size, TRUE);
	done = write_signed(message, (message->flags & CMSG_BARE_CONTENT_FLAG) != 0, &whole) &&
		message->stream.pfnStreamOutput(message->stream.pvArg, whole.data, whole.size, TRUE);
	buffer_free(&whole);
	return done;
}
