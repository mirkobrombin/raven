/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_CRYPT_PRIVATE_H
#define RAVEN_CRYPT_PRIVATE_H

/* The functions declared by wincrypt.h are this library's own. */
#define WINIMPM
#define CMSG_SIGNER_ENCODE_INFO_HAS_CMS_FIELDS
#define CMSG_SIGNED_ENCODE_INFO_HAS_CMS_FIELDS
#define CMSG_ENVELOPED_ENCODE_INFO_HAS_CMS_FIELDS
#define CRYPT_SIGN_MESSAGE_PARA_HAS_CMS_FIELDS
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <ncrypt.h>

#define MESSAGE_ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
#define LARGEST_HASH 64

enum { DER_INTEGER = 0x02, DER_BITS = 0x03, DER_OCTETS = 0x04, DER_NULL = 0x05, DER_OID = 0x06, DER_SEQUENCE = 0x30, DER_SET = 0x31 };

/* A range of bytes that belongs to someone else. */
struct span {
	const BYTE *data;
	DWORD size;
};

/* Bytes that grow. A failed allocation empties the buffer and stays recorded, so that only the end result needs a check. */
struct buffer {
	BYTE *data;
	DWORD size, room;
	BOOL failed;
};

/* One element: its tag, what it holds and all of its bytes. */
struct element {
	BYTE tag;
	struct span content, whole;
};

void *crypt_allocate(SIZE_T size);
void crypt_free(void *block);

BOOL der_next(struct span *from, struct element *out);
BOOL der_expect(struct span *from, BYTE tag, struct element *out);
BOOL der_optional(struct span *from, BYTE tag, struct element *out);
BOOL der_octets(const struct element *octets, struct buffer *out);
char *put_decimal(char *to, DWORD value, DWORD digits);
BOOL der_oid_text(struct span oid, char *text, DWORD room);

void buffer_put(struct buffer *to, const void *data, DWORD size);
void buffer_free(struct buffer *buffer);
DWORD der_open(struct buffer *to, BYTE tag);
void der_close(struct buffer *to, DWORD start);
void der_put(struct buffer *to, BYTE tag, const void *data, DWORD size);
void der_put_number(struct buffer *to, DWORD value);
void der_put_oid(struct buffer *to, const char *text);
void der_put_algorithm(struct buffer *to, const CRYPT_ALGORITHM_IDENTIFIER *algorithm);
void der_sort_set(struct buffer *to, DWORD start);

LPCWSTR hash_name(const char *oid);
DWORD hash_bytes(LPCWSTR name, const struct span *parts, DWORD count, BYTE *digest);
BOOL verify_hash(const CERT_PUBLIC_KEY_INFO *key, const CRYPT_ALGORITHM_IDENTIFIER *signature_algorithm, LPCWSTR hash, const BYTE *digest,
	DWORD digest_size, struct span signature);

/* A private key of a provider, or of the key storage when the use says so. */
struct private_key {
	ULONG_PTR handle;
	DWORD use;
};

BOOL sign_digest(const struct private_key *key, const CRYPT_ALGORITHM_IDENTIFIER *algorithm, LPCWSTR hash, const BYTE *digest, DWORD digest_size,
	struct buffer *signature);
BOOL certificate_key(const CERT_CONTEXT *certificate, struct private_key *key, BOOL *release);
void release_key(const struct private_key *key);
FARPROC storage_function(const char *name);
BOOL export_public_key(const struct private_key *key, struct buffer *info);
BOOL decrypt_key(const struct private_key *key, struct span encrypted, struct buffer *out);
void der_put_attributes(struct buffer *to, const CRYPT_ATTRIBUTE *attributes, DWORD count);
void der_put_integer(struct buffer *to, const CRYPT_INTEGER_BLOB *number);

#endif
