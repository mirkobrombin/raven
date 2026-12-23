/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_CRYPT_MESSAGE_H
#define RAVEN_CRYPT_MESSAGE_H

#include "crypt_private.h"

#define LONGEST_OID 128

/* Encoded items in the order they were read or added. */
struct items {
	struct buffer *at;
	DWORD count, room;
};

/* The parts of an encoded SignerInfo, which point into it. */
struct signer_parts {
	DWORD version;
	struct span issuer, serial, key_id, hash_algorithm, attributes, signature_algorithm, signature, other_attributes;
};

/* The parts of an encoded RecipientInfo that carries the content's key for the owner of a certificate. */
struct recipient_parts {
	DWORD version;
	struct span issuer, serial, key_id, algorithm, key;
};

struct message {
	LONG references;
	DWORD encoding, flags, asked, kind, version;
	BOOL writing, final, streaming, content_given, content_done, encrypted;
	CMSG_STREAM_INFO stream;
	HCRYPTPROV provider;
	char inner[LONGEST_OID];
	struct buffer input;
	/* The content as CMSG_CONTENT_PARAM gives it. When it is a structure, what is digested leaves its tag and length out. */
	struct buffer content;
	BOOL structured;
	struct items signers, certificates, revocations, recipients;
	struct buffer algorithm, digest, attributes;
	DWORD recipient;
	/* What the program asked to write. */
	struct writer *writer;
};

BOOL items_add(struct items *items, const void *data, DWORD size);
BOOL items_remove(struct items *items, DWORD index);
void items_free(struct items *items);

BOOL read_message(struct message *message);
BOOL read_signer(struct span encoded, struct signer_parts *out);
BOOL read_recipient(struct span encoded, struct recipient_parts *out);
BOOL read_algorithm(struct span encoded, char *oid, DWORD room, struct span *parameters);
struct span digested_content(const struct message *message);
BOOL verify_signer(struct message *message, DWORD index, const CERT_PUBLIC_KEY_INFO *key);
BOOL signer_digest(struct message *message, const struct signer_parts *signer, BYTE *digest, DWORD *size);
BOOL message_parameter(struct message *message, DWORD parameter, DWORD index, void *data, DWORD *size);
/* A store of the certificates and revocation lists a message carries. */
HCERTSTORE message_store(const struct message *message);
BOOL same_certificate(const CERT_INFO *info, struct span issuer, struct span serial);

BOOL give_bytes(void *out, DWORD *size, const void *data, DWORD count);
BOOL encrypt_content(struct message *message, struct buffer *key, struct buffer *algorithm, struct buffer *content);
BOOL decrypt_content(struct message *message, const CMSG_CTRL_DECRYPT_PARA *how, const struct recipient_parts *recipient);

BOOL write_update(struct message *message, const BYTE *data, DWORD size, BOOL final);
void writer_free(struct writer *writer);
BOOL write_signed(struct message *message, BOOL bare, struct buffer *out);

#endif
