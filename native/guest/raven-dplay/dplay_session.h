/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: a DirectPlay session, its players and groups, and the messages of [MC-DPL4CS] that keep the machines of a
 * session alike. */
#pragma once

#define INITGUID
#define COBJMACROS
#include <winsock2.h>
#include <windows.h>
#include <cguid.h>
#include <objbase.h>
#include <dplay.h>
#include <dplobby.h>
#include <string.h>

static inline BOOL same(REFGUID left, REFGUID right) { return !memcmp(left, right, sizeof(GUID)); }

/* ---- memory ---- */

void *make_room(SIZE_T size);
void give_back(void *memory);
void *copy_bytes(const void *bytes, DWORD size);
WCHAR *copy_text(const WCHAR *text);
/* A text of a program, which is ANSI when `narrow`. */
WCHAR *widen(const void *text, BOOL narrow);

/* Lays a structure and what it points at out in the buffer of a program, and counts what does not fit as well. */
typedef struct {
	BYTE *bytes;
	DWORD room, size;
} sheet;
/* Where the bytes went, or would have gone; NULL when there are none. */
void *lay(sheet *self, const void *bytes, DWORD size);
void *lay_text(sheet *self, const WCHAR *text, BOOL narrow);
/* Gives a program the bytes, or says how many there are: `size` holds the room of the buffer. */
HRESULT finish_sheet(const sheet *self, DWORD *size);

/* ---- players and groups ---- */

/* What a player or a group is, as the machines tell each other. */
enum { IS_SYSTEM = 1, IS_HOST = 2, IN_GROUP = 4, IS_LOCAL = 8 };

typedef struct {
	BYTE *bytes;
	DWORD size;
} blob;

typedef struct {
	DWORD *ids;
	DWORD count, room;
} id_list;
BOOL add_id(id_list *list, DWORD id);
BOOL remove_id(id_list *list, DWORD id);
BOOL has_id(const id_list *list, DWORD id);

typedef struct member {
	struct member *next;
	BOOL group;
	/* The host gave the ID away, and has not heard of the player yet. */
	BOOL awaited;
	/* `machine` is the system player of the machine that made it, which also owns a group unless a player does. */
	DWORD id, flags, shown, machine, version, parent, owner;
	WCHAR *names[2];
	/* What everyone sees, and what only this machine does. */
	blob data[2];
	/* Where its machine listens, as a stream and for datagrams. */
	SOCKADDR_IN places[2];
	HANDLE rings;
	id_list players, shortcuts;
	DWORD born;
	/* Of a system player: how many pings it left without an answer, and whether something came since the last one. */
	DWORD pings;
	BOOL talks;
} member;

void free_member(member *self);
HRESULT set_blob(blob *self, const void *bytes, DWORD size);
HRESULT set_names(member *self, const WCHAR *brief, const WCHAR *formal);

/* ---- messages that wait for a player ---- */

typedef struct envelope {
	struct envelope *next;
	/* `kind` is 0 for the bytes of a player and DPSYS_* otherwise. */
	DWORD from, to, kind;
	DWORD type, id, other, count, flags;
	WCHAR *names[2];
	blob data[2];
	DPSESSIONDESC2 about;
	DWORD priority, timeout, message, spent;
	void *context;
	HRESULT result;
} envelope;

/* ---- a session ---- */

/* A session that answered an enumeration. */
typedef struct found_session {
	struct found_session *next;
	DPSESSIONDESC2 about;
	WCHAR *name;
	SOCKADDR_IN host;
	DWORD heard;
} found_session;

/* A machine that joins, while the others learn about it. */
typedef struct joiner {
	struct joiner *next;
	DWORD id, missing, deadline;
	SOCKADDR_IN place;
} joiner;

/* A message that is too long to go at once, on its way out or in. */
typedef struct parcel {
	struct parcel *next;
	GUID id;
	SOCKADDR_IN place;
	BYTE *bytes, *seen;
	DWORD size, index, count, last;
} parcel;

typedef struct wire wire;
typedef struct session session;

/* One interface of a session; the ANSI and the Unicode ones share their table. */
typedef struct {
	IDirectPlay4 face;
	session *owner;
	BOOL narrow;
} door;

struct session {
	door doors[2];
	struct { IDirectPlay face; session *owner; } first;
	LONG references;
	CRITICAL_SECTION lock;

	/* How to reach the network: no place means everywhere, and `asks` that the player has to be asked for one. */
	BOOL ready, asks;
	WCHAR place[256];
	WORD port;
	wire *net;

	BOOL open, hosting, lost;
	DPSESSIONDESC2 about;
	WCHAR *name, *password;
	member *members;
	DWORD own, host, unique;
	joiner *joiners;

	envelope *inbox, **last;
	DWORD sent;

	found_session *found;
	/* An enumeration that goes on in the background. */
	BOOL looking;
	GUID looked_for;
	WCHAR *look_password;
	DWORD look_flags, look_every, look_last;

	/* A question to the host, one at a time: the command of the answer, and what came with it. */
	CRITICAL_SECTION questions;
	SOCKADDR_IN asked;
	DWORD expects, answer;
	HRESULT result;
	HANDLE answered;
	CONDITION_VARIABLE host_known;
	/* The players of a session that is only looked at. */
	BOOL visiting;
	member *visited;

	parcel *parcels, *arriving;
	DWORD last_ping;
};

HRESULT make_session(REFIID iid, void **out);
/* TCP/IP is the only provider there is; the player is asked for the place of the host when it is looked for. */
HRESULT choose_provider(session *self, const GUID *provider);
HRESULT query_session(session *self, REFIID iid, void **out);
ULONG reference_session(session *self);
ULONG release_session(session *self);
void fill_first_table(session *self);
void fill_tables(session *self);

/* ---- roster.c: all under the lock ---- */

member *member_of(session *self, DWORD id);
member *player_of(session *self, DWORD id);
member *group_of(session *self, DWORD id);
member *add_member(session *self, DWORD id, BOOL group);
/* The players without the system ones, which is what a program counts. */
DWORD count_players(session *self);
/* An ID that no one has; only the host gives them away. */
DWORD fresh_id(session *self);
/* Takes a player or a group out, with everything that says so to the local players. */
void drop_member(session *self, DWORD id);
/* Takes out a machine: its players, its groups and its system player. */
void drop_machine(session *self, DWORD id);
void clear_members(session *self);
void tell_created(session *self, const member *one);

/* ---- inbox.c: under the lock ---- */

/* Puts a message in front of every local player but one, and takes over nothing. */
void notify(session *self, const envelope *like, DWORD except);
HRESULT deliver(session *self, const envelope *like, DWORD to);
void clear_inbox(session *self, DWORD to);
HRESULT take_message(session *self, BOOL narrow, BOOL first, DPID *from, DPID *to, DWORD flags, void *data, DWORD *size);
void count_messages(session *self, BOOL narrow, DWORD from, DWORD to, DWORD *messages, DWORD *bytes);
void *lay_session(sheet *self, const DPSESSIONDESC2 *about, const WCHAR *name, const WCHAR *password, BOOL narrow);

/* ---- letters ---- */

enum {
	SESSIONS_REPLY = 1, FIND_SESSIONS = 2, PLAYERS_REPLY = 3, LIST_PLAYERS = 4, WANTS_PLAYER = 5, WANTS_GROUP = 6, ID_REPLY = 7,
	NEW_PLAYER = 8, NEW_GROUP = 9, PLAYER_GONE = 11, GROUP_GONE = 12, PLAYER_IN_GROUP = 13, PLAYER_OUT_OF_GROUP = 14, PLAYER_DATA = 15,
	PLAYER_RENAMED = 16, GROUP_DATA = 17, GROUP_RENAMED = 18, JOIN = 0x13, PIECE = 0x15, PING = 0x16, PONG = 0x17, YOU_ARE_DEAD = 0x18,
	WRAPPED = 0x19, SESSION_CHANGED = 0x1a, JOIN_REFUSED = 0x24, FORWARD = 0x25, FORWARD_SURELY = 0x26, GROUP_IN_GROUP = 0x27,
	GROUP_OUT_OF_GROUP = 0x28, ROSTER = 0x29, CHAT = 0x2d, NEW_MACHINE = 0x2e, MACHINE_KNOWN = 0x2f, SURE_PIECE = 0x30,
	PIECE_KEPT = 0x31, I_AM_HOST = 0x35, FORWARDED = 0x37, STILL_THERE = 0x38
};

/* What goes before the bytes of a message on the network, and the signature with the command behind it. */
enum { HEAD = 20, SIGNATURE = 0x79616c70, DIALECT = 14, PORT_OF_HOSTS = 47624, FIRST_PORT = 2300, LAST_PORT = 2400 };
/* What fits in one datagram, and in one message of a stream, whose size has 20 bits. */
enum { LARGEST_DATAGRAM = 65507, LARGEST_MESSAGE = 0xfffff };

typedef struct {
	BYTE *bytes;
	DWORD size, room;
	BOOL failed;
} letter;
/* Leaves the place of the head; without a command it holds the bytes of a player. */
void start_letter(letter *self, WORD command);
/* Where the bytes went, counted from the signature as all offsets in messages are. */
DWORD put(letter *self, const void *bytes, DWORD size);
DWORD put_number(letter *self, DWORD value);
/* 0 for a text that is not there. */
DWORD put_text(letter *self, const WCHAR *text);
void set_number(letter *self, DWORD at, DWORD value);
void put_member(letter *self, const session *owner, const member *one);
void put_roster(letter *self, session *owner, DWORD except);
void put_about(letter *self, const session *owner);

/* A message that came, from the signature on. */
typedef struct {
	const BYTE *bytes;
	DWORD size;
	SOCKADDR_IN from;
} received;
const void *part(const received *self, DWORD at, DWORD size);
DWORD number(const received *self, DWORD at);
/* A copy of the text at a place, or NULL. */
WCHAR *text_at(const received *self, DWORD at);
BOOL read_about(const received *self, DWORD at, DPSESSIONDESC2 *out);
/* Reads a player as put_member writes it, and moves `at` behind it. */
member *read_member(const received *self, DWORD *at, BOOL group);
/* The same in the shorter form of a roster. */
member *read_brief(const received *self, DWORD *at, BOOL group);

/* ---- talk.c: under the lock ---- */

/* Sends a letter and gives its memory back. */
HRESULT send_letter(session *self, letter *what, const SOCKADDR_IN *to, BOOL surely);
HRESULT send_to_member(session *self, letter *what, const member *to, BOOL surely);
/* Sends a letter to all other machines, or to the host for them where it passes everything on. */
HRESULT send_to_all(session *self, letter *what);
/* Gives a message to the members of a group on other machines and here; group 0 is everyone. */
HRESULT send_to_group(session *self, DWORD group, DWORD from, const void *bytes, DWORD size, BOOL surely, WORD command);
/* A message came; the head is off, and what is left starts with the signature unless a player sent it. */
void hear(session *self, const BYTE *bytes, DWORD size, const SOCKADDR_IN *from);
/* Ends the question that waits for an answer. */
void answer_question(session *self, HRESULT result);
void clear_parcels(session *self);
/* Whether a machine of the session listens there. */
member *machine_at(session *self, const SOCKADDR_IN *place);
/* The machine at the other end of a stream does not listen any more. */
void lose_place(session *self, const SOCKADDR_IN *place);
/* What has to happen now and then; gives the time until the next one. */
DWORD keep_time(session *self);
void look_for_sessions(session *self);
void become_host(session *self);

/* ---- wire.c ---- */

HRESULT start_wire(session *self);
/* Sends what is left, for a while, and ends the thread. Not under the lock. */
void stop_wire(session *self);
/* Listens where hosts are looked for. */
HRESULT listen_as_host(session *self);
void end_as_host(session *self);
HRESULT send_bytes(session *self, const SOCKADDR_IN *to, BYTE *bytes, DWORD size, BOOL surely);
/* The ports of this machine, in the order of member.places and without an address. */
void own_places(session *self, SOCKADDR_IN places[2]);
HRESULT resolve(const WCHAR *name, SOCKADDR_IN *out);
void wake_wire(session *self);

/* ---- join.c: what waits for the host; not under the lock ---- */

HRESULT ask_host(session *self, letter *what, const SOCKADDR_IN *host, DWORD answer, DWORD timeout);
HRESULT get_id(session *self, BOOL group, DWORD *out);
HRESULT open_session(session *self, DPSESSIONDESC2 *about, const WCHAR *name, const WCHAR *password, DWORD flags);
HRESULT close_session(session *self);
/* Collects the sessions for a while and gives a list of copies, which free_found() takes. */
HRESULT find_sessions(session *self, const GUID *application, const WCHAR *password, DWORD flags, DWORD timeout, found_session **out);
void free_found(found_session *list);

/* ---- address.c ---- */

HRESULT read_address(const void *bytes, GUID *provider, WCHAR place[256], WORD *port, BOOL *named);
HRESULT use_address(session *self, const void *bytes);
/* Puts the parts of an address together, behind one that tells the size of all. */
HRESULT write_address(const DPCOMPOUNDADDRESSELEMENT *parts, DWORD count, void *out, DWORD *size);
/* Goes through the parts of an address until the program has enough. */
HRESULT walk_address(const void *bytes, DWORD size, LPDPENUMADDRESSCALLBACK each, void *context);
/* Asks the player where the host is. */
HRESULT ask_place(session *self);

/* ---- service.c: the operations of all interfaces, under no lock ---- */

HRESULT create_member(session *self, BOOL group, DWORD parent, DPID *id, const WCHAR *brief, const WCHAR *formal, HANDLE rings, const void *data,
	DWORD size, DWORD flags);
HRESULT destroy_member(session *self, BOOL group, DPID id);
HRESULT change_group(session *self, DPID group, DPID one, BOOL groups, BOOL add);
HRESULT rename_member(session *self, BOOL group, DPID id, const WCHAR *brief, const WCHAR *formal, DWORD flags);
HRESULT change_data(session *self, BOOL group, DPID id, const void *data, DWORD size, DWORD flags);
HRESULT post_message(session *self, DPID from, DPID to, DWORD flags, const void *data, DWORD size);
HRESULT post_chat(session *self, DPID from, DPID to, DWORD flags, const WCHAR *text);
HRESULT connect_session(session *self, const DPLCONNECTION *how, BOOL narrow, DWORD flags);
/* The flags a program sees. */
DWORD shown_flags(const member *one);
