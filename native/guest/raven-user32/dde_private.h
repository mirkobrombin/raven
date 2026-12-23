/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_USER32_DDE_H
#define RAVEN_USER32_DDE_H

#include <windows.h>
#include <dde.h>
#include <ddeml.h>

/* The DDE Management Library over the messages of the DDE protocol, which programs that do without the library speak too. String handles
 * are global atoms, so they travel as they are. */

struct string_reference {
	struct string_reference *next;
	ATOM atom;
	DWORD count;
};

struct service {
	struct service *next;
	ATOM name;
};

/* A window conversations go through: a server has one for each, a client one for all that one call opened. */
struct port {
	HWND window;
	struct instance *instance;
	int conversations;
	/* While a client looks for servers: what it asked for, and whether it takes every one that answers. */
	struct conversation **found;
	HSZ service;
	BOOL all;
};

/* A link a client keeps to an item of a server. An update that waits for the client's answer holds the next one back. */
struct link {
	struct link *next;
	ATOM item;
	WORD format;
	WORD options;
	BOOL waiting;
	BOOL again;
};

struct transaction {
	struct transaction *next;
	DWORD id;
	UINT type;
	UINT format;
	ATOM item;
	HGLOBAL memory;
	BOOL synchronous;
	BOOL done;
	UINT error;
	WORD status;
	DWORD_PTR user;
	struct data *result;
};

struct held_message {
	struct held_message *next;
	UINT message;
	LPARAM lparam;
};

struct conversation {
	struct conversation *next;
	struct instance *instance;
	struct port *port;
	HWND peer;
	ATOM service, requested, topic;
	BOOL client;
	/* The program ended it, or the partner did: it is no longer valid, and goes once nothing uses it. */
	BOOL closed, ended;
	int uses;
	UINT error;
	WORD status;
	DWORD_PTR user;
	HCONVLIST list;
	CONVCONTEXT context;
	struct link *links;
	int advises;
	struct transaction *transactions;
	/* Transactions wait here while the program has its callback disabled. */
	BOOL blocked, block_next;
	struct held_message *held;
};

struct instance {
	struct instance *next;
	DWORD id;
	DWORD thread;
	PFNCALLBACK callback;
	DWORD flags;
	BOOL wide;
	UINT error;
	BOOL filter;
	int depth;
	HWND window;
	DWORD next_transaction;
	struct string_reference *strings;
	struct service *services;
	struct conversation *conversations;
};

/* The bytes behind a data handle. One the program marked as its own stays until it frees it; any other goes with the call it was given to. */
struct data {
	struct data *next;
	DWORD instance;
	HSZ item;
	UINT format;
	UINT flags;
	BOOL received;
	DWORD size;
	BYTE *bytes;
};

extern CRITICAL_SECTION dde_lock;

void *dde_allocate(SIZE_T size);
void dde_free(void *memory);
struct instance *dde_instance(DWORD id);
/* One more reference to an atom, for a message or a record that holds it. */
ATOM dde_copy_atom(ATOM atom);

struct data *dde_make_data(DWORD instance, const void *bytes, DWORD size, DWORD offset, HSZ item, UINT format, UINT flags);
struct data *dde_find_data(HDDEDATA handle);
void dde_drop_data(struct data *data);
/* After a call that took a data handle: frees it unless it is the program's own. */
void dde_took_data(HDDEDATA handle);

HDDEDATA dde_call(struct instance *instance, UINT type, UINT format, struct conversation *conversation, ATOM first, ATOM second, struct data *data,
	ULONG_PTR one, ULONG_PTR two);
struct conversation *dde_conversation(HCONV handle);
/* One that ended while the program is still told of it. */
struct conversation *dde_ended_conversation(HCONV handle);
struct instance *dde_next_instance(const struct instance *instance);
/* The library's record of a window of this process that its conversations go through. */
struct port *dde_port(HWND window);
struct port *dde_open_port(struct instance *instance);
struct conversation *dde_add_conversation(struct port *port, HWND peer, ATOM service, ATOM topic, BOOL client);
void dde_release_conversation(struct conversation *conversation);
/* Ends a conversation: tells the partner when `tell` is set and fails its transactions with `error`. */
void dde_end_conversation(struct conversation *conversation, BOOL tell, UINT error);
BOOL dde_post(struct conversation *conversation, UINT message, LPARAM lparam);
HGLOBAL dde_share(WORD flags, UINT format, const void *bytes, DWORD size);

/* Server side: a request for a conversation, a transaction, and an answer to an update. */
void dde_serve_connection(struct instance *instance, HWND client, ATOM service, ATOM topic);
void dde_serve(struct conversation *conversation, UINT message, LPARAM lparam);
void dde_update_answered(struct conversation *conversation, ATOM item);
void dde_replay(struct conversation *conversation);
/* Client side. */
void dde_answered(struct conversation *conversation, WORD status, UINT_PTR second);
void dde_received(struct conversation *conversation, HGLOBAL memory, ATOM item);
void dde_fail_transactions(struct conversation *conversation, UINT error);

#endif
