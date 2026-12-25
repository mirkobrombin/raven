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
	line *joins_by;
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
	IDirectPlay8LobbiedApplication *lobbied;
	DPNHANDLE lobby;
};

HRESULT make_session(role role, REFIID iid, void **out);
extern IDirectPlay8PeerVtbl peer_table;
extern IDirectPlay8ClientVtbl client_table;
extern IDirectPlay8ServerVtbl server_table;

/* ---- teller.c ---- */

telling *new_telling(DWORD kind, DWORD size);
void tell(session *self, telling *one);
/* Calls the handler for the next message; FALSE when there is none, or when another thread is at it. */
BOOL tell_next(session *self);
BOOL start_telling(session *self);
/* Outside the lock, when nothing more can happen. */
void stop_telling(session *self);
/* Waits for the event outside the lock, and lets the program hear meanwhile what no other thread tells it. */
void wait_for(session *self, HANDLE event);
operation *new_operation(session *self, deed_kind kind, void *context, BOOL waits);
/* The end of an operation: tells the program, or wakes whoever waits. */
void end_operation(session *self, operation *what, HRESULT status);
operation *operation_of(session *self, DPNHANDLE handle);
/* Leaves the lock, and waits for the operation of a synchronous call, which is gone then. Another one may have ended already: it is NULL here. */
HRESULT leave_operation(session *self, operation *what);
HRESULT make_pool(REFIID iid, void **out);

/* ---- roster.c ---- */

DPNID next_id(session *self);
entry *entry_of(session *self, DPNID id);
entry *player_of(session *self, DPNID id);
entry *group_of(session *self, DPNID id);
entry *add_entry(session *self, DPNID id, DWORD flags);
HRESULT set_entry(entry *self, DWORD which, const WCHAR *name, const void *data, DWORD size);
void drop_entry(session *self, entry *gone);
membership *membership_of(session *self, const entry *group, const entry *player);
BOOL add_membership(session *self, entry *group, entry *player);
void drop_membership(session *self, membership *gone);
DWORD count_players(const session *self);
void keep_deed(session *self, DWORD version, const BYTE *bytes, DWORD size);
void drop_deeds(session *self, DWORD before);
void clear_table(session *self);
/* What the program hears about it. */
void tell_player(session *self, entry *one);
void tell_player_gone(session *self, entry *one, DWORD why);
void tell_group(session *self, entry *one);
void tell_group_gone(session *self, entry *one, DWORD why);
void tell_membership(session *self, entry *group, entry *player, BOOL joined);
void tell_info(session *self, entry *one);

/* ---- core.c ---- */

void say(session *self, line *to, letter *what);
void say_to_all(session *self, letter *what, const entry *except);
/* The host changes the table, and everybody hears of it, in the order of its versions. */
BOOL is_hosting(const session *self);
void put_entry(letter *what, const entry *one, DWORD holes[3]);
void issue(session *self, letter *what);
void change_group(session *self, DWORD kind, DPNID group, DPNID player, DPNID asker, DWORD context);
void add_group(session *self, DWORD flags, const WCHAR *name, const void *data, DWORD size, DPNID asker, DWORD context);
void change_info(session *self, DPNID id, DWORD which, const WCHAR *name, const void *data, DWORD size, DPNID asker, DWORD context);
/* A new entry out of the numbers and pieces of a message. */
entry *take_entry(session *self, const view *what, DWORD at);
void player_leaves(session *self, entry *one, DWORD why);
/* Tells a player to leave, and everybody else that it did. */
void expel(session *self, entry *one, const void *data, DWORD size);
/* Somebody else's change, in the order of the host. */
void take_deed(session *self, DWORD kind, const view *what);
void hear_core(session *self, line *from, const BYTE *bytes, DWORD size);
void lose_line(session *self, line *gone, HRESULT status);
/* The session is over for this machine. */
void end_session(session *self, HRESULT why, const void *data, DWORD size);
void tell_description(session *self);
void put_description(const session *self, letter *what, DWORD holes[3]);
void fill_description(const session *self, letter *what, const DWORD holes[3], BOOL password);
BOOL read_description(const view *from, DWORD at, DPN_APPLICATION_DESC *out);
void drop_description(DPN_APPLICATION_DESC *self);
HRESULT copy_description(DPN_APPLICATION_DESC *out, const DPN_APPLICATION_DESC *from);

/* ---- traffic.c ---- */

/* The kinds of messages on a line. */
enum { SENT_CORE, SENT_DATA, SENT_PROMISED };
void receive(session *self, entry *from, const void *bytes, DWORD size, DWORD flags, BOOL answers, DWORD number);
HRESULT return_parcel(session *self, DPNHANDLE handle);
void drop_parcels(session *self);
/* One of the messages of an operation arrived, or never will. */
void piece_done(session *self, operation *what, HRESULT status);
void processed(session *self, DWORD number, HRESULT status);
void break_promises(session *self, const line *gone, HRESULT status);

/* ---- welcome.c ---- */

void send_hello(session *self, line *to);
void hear_hello(session *self, line *from, const view *what);
void hear_welcome(session *self, line *from, const view *what);
void hear_thanks(session *self, line *from);
void refuse(session *self, line *who, HRESULT why, const void *reply, DWORD size);
/* FALSE for the line of an earlier try, which may still be there. */
BOOL is_joining_by(const session *self, const line *by);
/* The end of joining a session, one way or the other. */
void join_failed(session *self, HRESULT why, const void *reply, DWORD size);
void call_player(session *self, entry *one);
/* The program had accepted somebody who did not come. */
void tell_aborted(session *self, void *context);
void send_back(session *self, void *buffer, void *context, HRESULT status);

/* ---- moving.c ---- */

/* The oldest player is the next host. */
void host_left(session *self, DWORD why);
void hear_move(session *self, line *from, DWORD kind, const view *what);
void check_move(session *self);
void tend_table(session *self, DWORD now, DWORD *wait);

/* ---- search.c ---- */

void tend_searches(session *self, DWORD now, DWORD *wait);
void hear_query(session *self, const SOCKADDR_IN *from, const BYTE *bytes, DWORD size);
void hear_response(session *self, const SOCKADDR_IN *from, const BYTE *bytes, DWORD size);
void end_search(session *self, search *gone, HRESULT status);

/* ---- wire.c ---- */

HRESULT open_wire(session *self, WORD port, BOOL searched);
/* A host is asked at the port that all sessions share. */
void listen_for_queries(session *self);
void close_wire(session *self);
void send_datagram(session *self, const SOCKADDR_IN *to, const BYTE *bytes, DWORD size);
line *new_link(session *self, const SOCKADDR_IN *there, link_kind kind, DPNID id);

/* ---- play.c ---- */

void free_session(session *self);
HRESULT session_query(session *self, const IID *own, REFIID iid, void **out);
ULONG session_release(session *self);

HRESULT session_initialize(session *self, void *user, PFNDPNMESSAGEHANDLER handler, DWORD flags);
HRESULT session_providers(session *self, const GUID *provider, DPN_SERVICE_PROVIDER_INFO *out, DWORD *size, DWORD *count, DWORD flags);
HRESULT session_enumerate(session *self, const DPN_APPLICATION_DESC *about, IDirectPlay8Address *host, IDirectPlay8Address *device, const void *data,
	DWORD size, DWORD count, DWORD pause, DWORD patience, void *context, DPNHANDLE *handle, DWORD flags);
HRESULT session_cancel(session *self, DPNHANDLE handle, DWORD flags);
HRESULT session_connect(session *self, const DPN_APPLICATION_DESC *about, IDirectPlay8Address *host, IDirectPlay8Address *device, const void *data,
	DWORD size, void *own_context, void *context, DPNHANDLE *handle, DWORD flags);
HRESULT session_host(session *self, const DPN_APPLICATION_DESC *about, IDirectPlay8Address **devices, DWORD count, void *own_context, DWORD flags);
HRESULT session_send(session *self, DPNID to, const DPN_BUFFER_DESC *buffers, DWORD count, DWORD patience, void *context, DPNHANDLE *handle, DWORD flags);
HRESULT session_queue(session *self, DPNID to, DWORD *messages, DWORD *bytes, DWORD flags);
HRESULT session_get_description(session *self, DPN_APPLICATION_DESC *out, DWORD *size);
HRESULT session_set_description(session *self, const DPN_APPLICATION_DESC *about);
HRESULT session_close(session *self, DWORD flags);
HRESULT session_return(session *self, DPNHANDLE handle);
HRESULT session_get_caps(session *self, DPN_CAPS *out);
HRESULT session_set_caps(session *self, const DPN_CAPS *in);
HRESULT session_get_provider(session *self, const GUID *provider, DPN_SP_CAPS *out);
HRESULT session_set_provider(session *self, const GUID *provider, const DPN_SP_CAPS *in);
HRESULT session_connection(session *self, DPNID id, DPN_CONNECTION_INFO *out);
HRESULT session_lobby(session *self, DPNHANDLE handle, IDirectPlay8LobbiedApplication *lobbied, DWORD flags);
HRESULT session_addresses(session *self, IDirectPlay8Address **out, DWORD *count);
HRESULT session_address(session *self, DPNID id, IDirectPlay8Address **out);

/* ---- members.c ---- */

HRESULT session_set_info(session *self, const DPN_PLAYER_INFO *info, void *context, DPNHANDLE *handle, DWORD flags);
HRESULT session_get_info(session *self, DPNID id, DPN_PLAYER_INFO *out, DWORD *size);
HRESULT session_new_group(session *self, const DPN_GROUP_INFO *info, void *group_context, void *context, DPNHANDLE *handle, DWORD flags);
/* Ends a group with a player 0, and changes who is in it otherwise. */
HRESULT session_change_group(session *self, DWORD kind, DPNID group, DPNID player, void *context, DPNHANDLE *handle, DWORD flags);
HRESULT session_set_group(session *self, DPNID id, const DPN_GROUP_INFO *info, void *context, DPNHANDLE *handle, DWORD flags);
HRESULT session_get_group(session *self, DPNID id, DPN_GROUP_INFO *out, DWORD *size);
HRESULT session_list(session *self, DPNID *out, DWORD *count, DWORD flags);
HRESULT session_members(session *self, DPNID group, DPNID *out, DWORD *count);
HRESULT session_context(session *self, DPNID id, BOOL group, void **out);
HRESULT session_expel(session *self, DPNID id, const void *data, DWORD size);
HRESULT session_terminate(session *self, const void *data, DWORD size);

/* ---- lobby.c ---- */

HRESULT make_lobbied(REFIID iid, void **out);
HRESULT make_lobby_client(REFIID iid, void **out);
