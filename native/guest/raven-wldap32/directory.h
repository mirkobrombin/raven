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

typedef struct connection {
	LDAP public;
	LONG references;
	CRITICAL_SECTION lock, sending;
	CONDITION_VARIABLE heard;
	SOCKET socket;
	BOOL datagrams, connected, lost, reading, secure, bound;
	char *hosts, *host, *service, *domain, *mechanism;
	ULONG port, next_id, hops, wait, send_wait, ping_after, ping_wait, ping_limit, name_flags, sspi_flags;
	BOOL signs, seals, area, only_address, keeps_alive, quick_bind, per_message, prompts;
	/* The last answer of the server that says more than its number. */
	char *matched, *said, *extended;
	security tls, signature;
	pile raw, plain;
	request *requests;
	/* What the last bind said, for the servers that this one sends to. */
	char *user, *password;
	SEC_WINNT_AUTH_IDENTITY_W *identity;
	ULONG method;
	struct connection *others, *next;
	LDAP_REFERRAL_CALLBACK callbacks;
	QUERYCLIENTCERT *asks_certificate;
	VERIFYSERVERCERT *checks_certificate;
} connection;

connection *connection_of(LDAP *ld);
connection *new_connection(const char *hosts, ULONG port, BOOL secure);
void reference_connection(connection *self);
void release_connection(connection *self);
/* Remembers an error for this thread and for the connection, and gives it back. */
ULONG report(connection *self, ULONG status);
void set_last_error(ULONG status);

/* ---- the network, wire.c: not under the lock ---- */

ULONG open_wire(connection *self, DWORD wait);
void close_wire(connection *self);
ULONG send_bytes(connection *self, const BYTE *bytes, DWORD size);
/* Waits for bytes and reads them into `plain`; LDAP_TIMEOUT when none came. Only one thread at a time reads. */
ULONG read_bytes(connection *self, DWORD wait);
ULONG send_all(connection *self, const void *bytes, DWORD size);
ULONG receive_some(connection *self, pile *into, DWORD wait);
BOOL add_bytes(pile *to, const void *bytes, DWORD size);
void drop_bytes(pile *from, DWORD size);

/* ---- TLS and signatures, secure.c ---- */

ULONG start_tls(connection *self, DWORD wait);
ULONG protect(connection *self, security *by, const BYTE *bytes, DWORD size);
/* Turns what came over the network into what the server said, as far as it is whole. */
ULONG unprotect(connection *self, security *by, pile *from, pile *to);
void end_security(security *self);

/* ---- requests, request.c ---- */

struct request {
	request *next;
	ULONG id;
	BYTE tag;
	BOOL done;
	message *first, *last;
	/* What was asked for, to ask another server for the same: the entry, the scope of a search, and all that follows. */
	char *target;
	ULONG scope;
	BYTE *rest;
	DWORD rest_size;
	/* A datagram that may have to be sent again. */
	BYTE *sent;
	DWORD sent_size;
};

typedef struct {
	writer to;
	DWORD whole, operation, rest;
	ULONG id, scope;
	BYTE tag;
	char *target;
} draft;

/* Connects when that was not done yet, and begins a message. */
ULONG begin_request(connection *self, draft *out, BYTE tag);
/* Writes the entry that the operation is about, whose text the draft takes over, and the scope of a search. */
void put_target(draft *to, char *target, ULONG scope);
/* Ends the message with its controls, and sends it; the draft is gone after it. `id` is NULL when no answer comes. */
ULONG send_request(connection *self, draft *what, void *const *controls, BOOL narrow, ULONG *id);
/* These two only under the lock. */
request *request_of(connection *self, ULONG id);
void remove_request(connection *self, request *gone);

/* ---- answers, result.c ---- */

message *message_of(LDAPMessage *public);
/* The answer to a request: its type, 0 when none came in time, or -1. */
ULONG take_result(connection *self, ULONG id, ULONG all, const struct l_timeval *timeout, LDAPMessage **out);
/* The code of an answer, whose texts the connection keeps. */
ULONG read_result(connection *self, const message *from, part *rest);
/* Waits for the answer to what was sent well, and gives its code. The number is read after the request that writes it. */
ULONG finish_request(connection *self, ULONG status, const ULONG *id, LDAPMessage **out);
ULONG number_or_error(connection *self, ULONG status, const ULONG *id);
ULONG bind_as(connection *self, const char *user, const char *password, ULONG method, const SEC_WINNT_AUTH_IDENTITY_W *identity);
/* Whether an answer names other servers that were not asked yet, refer.c; under the lock. */
BOOL may_follow(const connection *self, const request *what);
/* Asks them, and puts what they say into the answer; not under the lock. */
void follow_references(connection *self, ULONG id);

/* ---- filters, controls and names ---- */

BOOL put_filter(writer *to, const char *text);
void put_controls(writer *to, void *const *controls, BOOL narrow);
void **read_controls(const part *from, BOOL narrow);
void free_controls(void **controls);
void free_control(void *control);
void *new_control(const char *identity, writer *value, BOOL critical, BOOL narrow);
const LDAPControlA *find_control(void *const *controls, const char *identity, BOOL narrow);

#endif
