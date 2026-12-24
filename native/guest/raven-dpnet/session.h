/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: a session of DirectPlay 8, [MC-DPL8CS], and what its parts share. */
#pragma once

#include "line.h"
#include <dpaddr.h>
#include <dplobby8.h>

static inline BOOL same(REFGUID one, REFGUID other) { return !memcmp(one, other, sizeof(GUID)); }

typedef enum { IS_PEER, IS_CLIENT, IS_SERVER } role;
typedef enum { STAYS_ALONE, JOINS, PLAYS, HOSTS, LEAVES } session_state;

/* The messages between the machines of a session. */
enum {
	SAYS_HELLO = 0xc1, SAYS_WELCOME, SAYS_THANKS, SAYS_WHO, SAYS_NO, CALL_PLAYER, CALL_FAILED, PLAYER_MISSED_YOU, TABLE_VERSION, TABLE_SETTLED, ASKS_FOR_TABLE,
	SENDS_TABLE, HOST_MOVES, HOST_MOVED, SESSION_CHANGED, PLAYER_CAME, PLAYER_LEFT, ASKS_NEW_GROUP, ASKS_JOIN_GROUP, ASKS_LEAVE_GROUP, ASKS_END_GROUP,
	ASKS_CHANGE, GROUP_CAME, GROUP_LEFT, PLAYER_IN_GROUP, PLAYER_OUT_OF_GROUP, INFO_CHANGED, SESSION_ENDS = 0xdf, ASKS_PROCESSED, IS_PROCESSED, ASKS_IF_THERE,
	ARE_YOU_THERE, IS_THERE
};
/* The flags of a player or a group in the name table. */
enum {
	ENTRY_LOCAL = 0x01, ENTRY_HOST = 0x02, ENTRY_GROUP = 0x10, ENTRY_AUTODESTRUCT = 0x40, ENTRY_PEER = 0x100, ENTRY_CLIENT = 0x200, ENTRY_SERVER = 0x400,
	ENTRY_CONNECTING = 0x1000, ENTRY_AVAILABLE = 0x2000
};
/* DirectX 9, and the first port that a session looks at. */
enum { NET_VERSION = 8, FIRST_PORT = 2302, LAST_PORT = 2400, LARGEST_QUERY = 983, DESCRIPTION_SIZE = 80 };

/* ---- letters.c ---- */

/* A message being made. A piece of memory in it is named by its place, counted from the end of the first number, and its size. */
typedef struct {
	BYTE *bytes;
	DWORD size, room;
	BOOL failed;
} letter;

/* A message being read. */
typedef struct {
	const BYTE *bytes;
	DWORD size;
} view;

void start_letter(letter *self, DWORD kind);
void put(letter *self, const void *bytes, DWORD size);
void put_number(letter *self, DWORD number);
/* Leaves a place for a piece, and fills it. */
DWORD put_hole(letter *self);
void fill_hole(letter *self, DWORD hole, const void *bytes, DWORD size);
void drop_letter(letter *self);
/* The number at a place of the message, 0 behind its end. */
DWORD number_at(const view *self, DWORD at);
/* The piece that the place and the size at `at` name; FALSE when it is not inside. An empty one is NULL. */
BOOL piece_at(const view *self, DWORD at, const BYTE **bytes, DWORD *size);
/* A copy of a text in a message, which may lack its end; NULL when there is none. */
WCHAR *text_of(const BYTE *bytes, DWORD size);
WCHAR *copy_text(const WCHAR *text);
void *copy_bytes(const void *bytes, DWORD size);
DWORD text_size(const WCHAR *text);

/* ---- address.c ---- */

HRESULT make_address(REFIID iid, void **out);
/* The address of a machine for the program. */
IDirectPlay8Address *address_of(const SOCKADDR_IN *from);
/* Reads the machine and the port of an address; whether they are in it is told apart. */
HRESULT read_address(IDirectPlay8Address *from, SOCKADDR_IN *out, BOOL *has_host, BOOL *has_port);
char *url_of(const SOCKADDR_IN *there);
BOOL read_url(const BYTE *text, DWORD size, SOCKADDR_IN *out);

/* ---- the session ---- */

typedef struct entry {
	struct entry *next;
	DPNID id, owner;
	DWORD flags, version, net_version, reported, missing;
	WCHAR *name;
	BYTE *data;
	DWORD data_size;
	SOCKADDR_IN there;
	line *line;
	void *context;
	/* The program knows of it. */
	BOOL shown;
} entry;

typedef struct membership {
	struct membership *next;
	entry *group, *player;
	DWORD version;
} membership;

/* A change of the name table, kept until everybody has it, for whoever hosts next. */
typedef struct deed {
	struct deed *next;
	DWORD version, kind, size;
	BYTE bytes[];
} deed;

typedef enum { DOES_CONNECT, DOES_ENUMERATE, DOES_SEND, DOES_CHANGE } deed_kind;

/* What a program started and hears the end of, or waits for. */
typedef struct operation {
	struct operation *next;
	DPNHANDLE handle;
	deed_kind kind;
	void *context;
	HRESULT status;
	/* The messages that are still on their way. */
	DWORD left;
	BOOL quiet, guaranteed;
	HANDLE waits;
	DWORD started, rtt, retries;
	DPN_BUFFER_DESC *buffers;
	DWORD buffer_count;
	/* The context of a group that a peer asked the host for. */
	void *group_context;
	DPNID made;
} operation;

/* Looks for hosts. */
typedef struct search {
	struct search *next;
	operation *what;
	GUID application;
	BYTE *data;
	DWORD size, left, pause, patience, due, sent[16];
	BOOL forever, endless;
	WORD number;
	SOCKADDR_IN there;
	void *context;
} search;

/* Somebody wants to hear when the program has dealt with a message. */
typedef struct promise {
	struct promise *next;
	DWORD number;
	line *line;
	operation *what;
} promise;

/* Data the program keeps after its handler returned. */
typedef struct parcel {
	struct parcel *next;
	DPNHANDLE handle;
	BYTE *bytes;
	DPNID from;
	DWORD number;
	/* The sender hears when it is given back. */
	BOOL answers;
} parcel;

typedef enum { TO_HOST, TO_PLAYER, FROM_SOMEBODY } link_kind;

/* What the session knows about whoever is at the other end of a line. */
typedef struct {
	link_kind kind;
	DPNID id;
	entry *player;
	/* The question to the program whether this one may come in. */
	struct telling *asks;
	BOOL welcomed;
	HRESULT refusal;
} link;

typedef struct session session;

/* One call of the program's handler. */
typedef struct telling {
	struct telling *next;
	DWORD kind;
	union {
		DPNMSG_ADD_PLAYER_TO_GROUP add;
		DPNMSG_REMOVE_PLAYER_FROM_GROUP remove;
		DPNMSG_ASYNC_OP_COMPLETE complete;
		DPNMSG_CONNECT_COMPLETE connected;
		DPNMSG_CREATE_GROUP new_group;
		DPNMSG_CREATE_PLAYER new_player;
		DPNMSG_DESTROY_GROUP group_gone;
		DPNMSG_DESTROY_PLAYER player_gone;
		DPNMSG_ENUM_HOSTS_QUERY query;
		DPNMSG_ENUM_HOSTS_RESPONSE response;
		DPNMSG_GROUP_INFO info;
		DPNMSG_HOST_MIGRATE moved;
		DPNMSG_INDICATE_CONNECT asks;
		DPNMSG_INDICATED_CONNECT_ABORTED aborted;
		DPNMSG_RECEIVE receive;
		DPNMSG_RETURN_BUFFER back;
		DPNMSG_SEND_COMPLETE sent;
		DPNMSG_TERMINATE_SESSION ends;
	} what;
	/* Whose contexts the message carries, as they are when the program hears it. */
	entry *player, *group;
	/* What happens under the lock after the handler returned. */
	void (*after)(session *self, struct telling *one, HRESULT answer);
	line *line;
	BYTE *bytes;
	DWORD size, number;
	SOCKADDR_IN there;
	BOOL answers;
	DPN_APPLICATION_DESC about;
	/* Is set once the handler returned. */
	HANDLE waits;
} telling;

struct session {
	union {
		IDirectPlay8Peer peer;
		IDirectPlay8Client client;
		IDirectPlay8Server server;
	} face;
	LONG references;
	role role;
	CRITICAL_SECTION lock;
	void *user;
	PFNDPNMESSAGEHANDLER handler;
	session_state state;
	DPN_CAPS_EX caps;
	DPN_SP_CAPS provider;
	line_limits limits;
	/* The session as the host describes it. */
	DPN_APPLICATION_DESC about;
	/* The player of this machine, before there is one in the table. */
	WCHAR *name;
	BYTE *data;
	DWORD data_size;
	void *own_context;
	entry *entries;
	membership *memberships;
	entry *own, *host;
	DWORD version, settled;
	deed *deeds;
	/* The host that begins its work waits for as many versions. */
	BOOL moves;
	DPNID table_from, old_host;
	DWORD moves_by;
	/* Joining. */
	operation *joins;
	WCHAR *password;
	BYTE *hello;
	DWORD hello_size;
	DPN_APPLICATION_DESC wanted;
	operation *operations;
	search *searches;
	promise *promises;
	parcel *parcels;
	DWORD last_handle, last_promise;
	WORD last_search;
	/* The network. */
	SOCKET socket, asked;
	SOCKADDR_IN here;
	HANDLE wakes, worker;
	BOOL worker_ends;
	line *lines;
	/* The program's handler. */
	telling *first, **last;
	HANDLE tells, teller;
	void *desk;
	DWORD telling_thread, depth;
	BOOL closing;
	/* Its last reference went away while its handler ran. */
	BOOL dies;
	session *next_session;
	/* The game that a lobby started. */
