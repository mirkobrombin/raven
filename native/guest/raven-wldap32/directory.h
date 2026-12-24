/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: a client of LDAP directories, over TCP and UDP, with TLS and the signatures of SSPI. */
#ifndef RAVEN_WLDAP32_DIRECTORY_H
#define RAVEN_WLDAP32_DIRECTORY_H

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define SECURITY_WIN32
#include <sspi.h>
#include <schannel.h>
/* The functions of these headers are the ones that this component exports. */
#undef DECLSPEC_IMPORT
#define DECLSPEC_IMPORT
#define _WINBER_
#include <winldap.h>
#include <winber.h>

/* ---- memory and text, text.c ---- */

void *make_room(SIZE_T size);
void give_back(void *memory);
void *copy_bytes(const void *bytes, SIZE_T size);
/* The text of a program, in its code page or in UTF-16, as directories have it. */
char *to_utf8(const void *text, BOOL narrow);
/* UTF-8 of `size` bytes, or up to its end with -1, as a program wants it. */
void *from_utf8(const char *text, int size, BOOL narrow);
/* Lists that end with NULL, whose items are freed too. */
void free_list(void **list);
DWORD list_length(void *const *list);

/* ---- BER, ber.c ---- */

typedef struct {
	const BYTE *at, *end;
} part;

typedef struct {
	BYTE *bytes;
	DWORD size, room;
	BOOL failed;
} writer;

enum { BOOLEAN_TAG = 1, INTEGER_TAG = 2, OCTETS_TAG = 4, NULL_TAG = 5, ENUM_TAG = 10, SEQUENCE_TAG = 0x30, SET_TAG = 0x31 };

void put_raw(writer *to, const void *bytes, DWORD size);
/* Begins an element whose size is not known yet, and gives its place for its end. */
DWORD begin(writer *to, BYTE tag);
void end(writer *to, DWORD at);
void put_bytes(writer *to, BYTE tag, const void *bytes, DWORD size);
void put_text(writer *to, BYTE tag, const char *text);
void put_number(writer *to, BYTE tag, LONG value);
void put_flag(writer *to, BYTE tag, BOOL value);
void drop_writer(writer *of);
BOOL next_part(part *from, BYTE *tag, part *out);
/* The next element, when it has this tag. */
BOOL take_part(part *from, BYTE tag, part *out);
BOOL take_number(part *from, BYTE tag, LONG *out);
LONG number_of(const part *from);
char *text_of(const part *from);
void *shown_text(const part *from, BOOL narrow);
struct berval *value_of(const part *from);

/* What a program walks through the attributes of an entry with. */
BerElement *new_walk(const part *over);
part *walk_of(BerElement *element);

/* ---- connections ---- */

typedef struct request request;

typedef struct message {
	LDAPMessage public;
	BYTE *bytes;
	/* What follows the tag of the operation, and the controls. */
	part body, controls;
} message;

typedef struct {
	BYTE *bytes;
	DWORD size, room;
} pile;

typedef struct {
	CredHandle credentials;
	CtxtHandle context;
	BOOL has_credentials, has_context;
	/* What goes over the network once it is agreed: TLS, or the signatures of the bind. */
	BOOL works, seals;
	DWORD header, trailer, most;
} security;
