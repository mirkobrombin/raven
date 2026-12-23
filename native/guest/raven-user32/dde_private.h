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
