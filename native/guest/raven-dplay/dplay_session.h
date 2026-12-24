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
