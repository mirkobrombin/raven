/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: how a lobby and the game it starts share the way to a session, and send each other messages. */
#pragma once

#include "dplay_session.h"

/* A connection as one block, whose texts are wide and lie at offsets from its start; 0 is one that is not there. It has no pointers in it,
 * since the lobby and the game may be of different widths. */
typedef struct {
	DWORD size, flags, session_flags, most_players, players, reserved[2], user[4];
	GUID instance, application, provider;
	BOOL has_player;
	DWORD session_name, password, brief, formal, address, address_size;
} packed_way;

packed_way *pack_way(const DPLCONNECTION *how, BOOL narrow);
/* The connection in the buffer of a program. */
HRESULT show_way(const packed_way *way, BOOL narrow, void *out, DWORD *size);

/* The memory a lobby shares with a game it started, which is named after the process of the game. */
typedef struct link link;
link *make_link(DWORD process);
link *open_link(DWORD process);
void close_link(link *self);
HRESULT put_way(link *self, const packed_way *way);
/* A copy, or NULL while there is none. */
packed_way *get_way(link *self);
void drop_way(link *self);
/* Sends a message to the other side, and takes one it sent; the game sends upwards. */
HRESULT send_up(link *self, BOOL up, DWORD flags, const void *bytes, DWORD size);
HRESULT take_down(link *self, BOOL up, DWORD *flags, void *bytes, DWORD *size);
/* The event that is set while messages wait. */
HANDLE link_rings(link *self, BOOL up);
/* The event of a connection that came. */
HANDLE link_ready(link *self);

HRESULT make_lobby(REFIID iid, void **out);
