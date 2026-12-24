/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: the messages that wait for the players of this machine. */
#include "dplay_session.h"

static void free_envelope(envelope *self)
{
	give_back(self->names[0]);
	give_back(self->names[1]);
	give_back(self->data[0].bytes);
	give_back(self->data[1].bytes);
	give_back(self);
}

HRESULT deliver(session *self, const envelope *like, DWORD to)
{
	member *const player = player_of(self, to);
	envelope *made;
	int index;
	if (!player || !(player->flags & IS_LOCAL))
		return DPERR_INVALIDPLAYER;
	if (!(made = make_room(sizeof *made)))
		return DPERR_OUTOFMEMORY;
	*made = *like;
	made->next = NULL;
	made->to = to;
	for (index = 0; index < 2; ++index) {
		made->names[index] = copy_text(like->names[index]);
		made->data[index] = (blob){0};
		set_blob(made->data + index, like->data[index].bytes, like->data[index].size);
	}
	*self->last = made;
	self->last = &made->next;
	if (player->rings)
		SetEvent(player->rings);
	return DP_OK;
}

void notify(session *self, const envelope *like, DWORD except)
{
	const member *one;
	for (one = self->members; one; one = one->next)
		if (!one->group && !one->awaited && one->id != except && (one->flags & (IS_LOCAL | IS_SYSTEM)) == IS_LOCAL)
			deliver(self, like, one->id);
}

static void take_out(session *self, envelope **link)
{
	envelope *const one = *link;
	if (!(*link = one->next))
		self->last = link;
	free_envelope(one);
}

void clear_inbox(session *self, DWORD to)
{
	envelope **link = &self->inbox;
	while (*link)
		if (!to || (*link)->to == to)
			take_out(self, link);
		else
			link = &(*link)->next;
}

/* ---- the form a program reads ---- */

void *lay_session(sheet *self, const DPSESSIONDESC2 *about, const WCHAR *name, const WCHAR *password, BOOL narrow)
{
	DPSESSIONDESC2 made = *about, *const place = lay(self, NULL, sizeof made);
	made.dwSize = sizeof made;
	made.lpszSessionName = lay_text(self, name, narrow);
	made.lpszPassword = lay_text(self, password, narrow);
	if (place)
		*place = made;
	return place;
}

static DPNAME lay_name(sheet *self, WCHAR *const names[2], BOOL narrow)
{
	DPNAME made = {sizeof made};
	made.lpszShortName = lay_text(self, names[0], narrow);
	made.lpszLongName = lay_text(self, names[1], narrow);
	return made;
}

/* The structure goes first, and what it points at behind it. */
#define LAY(type, ...) \
	do { \
		type *const place = lay(self, NULL, sizeof *place); \
		const type made = {__VA_ARGS__}; \
		if (place) \
			*place = made; \
	} while (0)

static void lay_message(sheet *self, const envelope *one, BOOL narrow)
{
	switch (one->kind) {
	case 0:
		lay(self, one->data[0].bytes, one->data[0].size);
		break;
	case DPSYS_CREATEPLAYERORGROUP: {
		DPMSG_CREATEPLAYERORGROUP made = {one->kind, one->type, one->id, one->count}, *const place = lay(self, NULL, sizeof made);
		made.lpData = lay(self, one->data[0].bytes, one->data[0].size);
		made.dwDataSize = one->data[0].size;
		made.dpnName = lay_name(self, one->names, narrow);
		made.dpIdParent = one->other;
		made.dwFlags = one->flags;
		if (place)
			*place = made;
		break;
	}
	case DPSYS_DESTROYPLAYERORGROUP: {
		DPMSG_DESTROYPLAYERORGROUP made = {one->kind, one->type, one->id}, *const place = lay(self, NULL, sizeof made);
		made.lpLocalData = lay(self, one->data[1].bytes, one->data[1].size);
		made.dwLocalDataSize = one->data[1].size;
		made.lpRemoteData = lay(self, one->data[0].bytes, one->data[0].size);
		made.dwRemoteDataSize = one->data[0].size;
		made.dpnName = lay_name(self, one->names, narrow);
		made.dpIdParent = one->other;
		made.dwFlags = one->flags;
		if (place)
			*place = made;
		break;
	}
	case DPSYS_ADDPLAYERTOGROUP: case DPSYS_DELETEPLAYERFROMGROUP: case DPSYS_ADDGROUPTOGROUP: case DPSYS_DELETEGROUPFROMGROUP:
		LAY(DPMSG_ADDPLAYERTOGROUP, one->kind, one->id, one->other);
		break;
	case DPSYS_SETPLAYERORGROUPDATA: {
		DPMSG_SETPLAYERORGROUPDATA made = {one->kind, one->type, one->id}, *const place = lay(self, NULL, sizeof made);
		made.lpData = lay(self, one->data[0].bytes, one->data[0].size);
		made.dwDataSize = one->data[0].size;
		if (place)
			*place = made;
		break;
	}
	case DPSYS_SETPLAYERORGROUPNAME: {
		DPMSG_SETPLAYERORGROUPNAME made = {one->kind, one->type, one->id}, *const place = lay(self, NULL, sizeof made);
		made.dpnName = lay_name(self, one->names, narrow);
		if (place)
			*place = made;
		break;
	}
	case DPSYS_SETSESSIONDESC: {
		DPMSG_SETSESSIONDESC made = {one->kind, one->about}, *const place = lay(self, NULL, sizeof made);
		made.dpDesc.lpszSessionName = lay_text(self, one->names[0], narrow);
		made.dpDesc.lpszPassword = lay_text(self, one->names[1], narrow);
		if (place)
			*place = made;
		break;
	}
	case DPSYS_CHAT: {
		DPMSG_CHAT made = {one->kind, one->flags, one->id, one->type ? 0 : one->other, one->type ? one->other : 0}, *const place = lay(self, NULL, sizeof made);
		DPCHAT chat = {sizeof chat, one->flags}, *const inner = lay(self, NULL, sizeof chat);
		made.lpChat = inner;
		chat.lpszMessage = lay_text(self, one->names[0], narrow);
		if (inner)
			*inner = chat;
		if (place)
			*place = made;
		break;
	}
	case DPSYS_SETGROUPOWNER:
		LAY(DPMSG_SETGROUPOWNER, one->kind, one->id, one->other, one->type);
		break;
	case DPSYS_SENDCOMPLETE:
		LAY(DPMSG_SENDCOMPLETE, one->kind, one->id, one->other, one->flags, one->priority, one->timeout, one->context, one->message, one->result,
			one->spent);
		break;
	default:
		LAY(DPMSG_GENERIC, one->kind);
	}
}

/* The messages of the first version have their names inside, and say less. */
typedef struct {
	DWORD kind, type;
	DPID id;
	char formal[DPLONGNAMELEN], brief[DPSHORTNAMELEN];
	DWORD count;
} first_created;

typedef struct {
	DWORD kind;
	DPID id;
} first_gone;

enum { FIRST_GROUP_GONE = 0x20 };

static void lay_first_message(sheet *self, const envelope *one)
{
	first_created *place;
	switch (one->kind) {
	case DPSYS_CREATEPLAYERORGROUP:
		if (!(place = lay(self, NULL, sizeof *place)))
			break;
		*place = (first_created){one->kind, one->type, one->id, {0}, {0}, one->count};
		if (one->names[1])
			WideCharToMultiByte(CP_ACP, 0, one->names[1], -1, place->formal, DPLONGNAMELEN - 1, NULL, NULL);
		if (one->names[0])
			WideCharToMultiByte(CP_ACP, 0, one->names[0], -1, place->brief, DPSHORTNAMELEN - 1, NULL, NULL);
		break;
	case DPSYS_DESTROYPLAYERORGROUP:
		LAY(first_gone, one->type == DPPLAYERTYPE_GROUP ? FIRST_GROUP_GONE : one->kind, one->id);
		break;
	default:
		lay_message(self, one, TRUE);
	}
}

/* The first version knows no other messages of the system than these. */
static BOOL known_first(const envelope *one)
{
	return !one->kind || one->kind == DPSYS_CREATEPLAYERORGROUP || one->kind == DPSYS_DESTROYPLAYERORGROUP || one->kind == DPSYS_ADDPLAYERTOGROUP ||
		one->kind == DPSYS_DELETEPLAYERFROMGROUP || one->kind == DPSYS_SESSIONLOST;
}

HRESULT take_message(session *self, BOOL narrow, BOOL first, DPID *from, DPID *to, DWORD flags, void *data, DWORD *size)
{
	envelope **link = &self->inbox;
	sheet counted = {0}, given = {data, *size};
	while (*link) {
		const envelope *const one = *link;
		if (first && !known_first(one))
			take_out(self, link);
		else if ((!(flags & DPRECEIVE_TOPLAYER) || one->to == *to) && (!(flags & DPRECEIVE_FROMPLAYER) || one->from == *from))
			break;
		else
			link = &(*link)->next;
	}
	if (!*link)
		return DPERR_NOMESSAGES;
	*from = (*link)->from;
	*to = (*link)->to;
	if (first)
		lay_first_message(&counted, *link);
	else
		lay_message(&counted, *link, narrow);
	*size = counted.size;
	if (!data || given.room < counted.size)
		return DPERR_BUFFERTOOSMALL;
	if (first)
		lay_first_message(&given, *link);
	else
		lay_message(&given, *link, narrow);
	if (!(flags & DPRECEIVE_PEEK))
		take_out(self, link);
	return DP_OK;
}

void count_messages(session *self, BOOL narrow, DWORD from, DWORD to, DWORD *messages, DWORD *bytes)
{
	const envelope *one;
	*messages = *bytes = 0;
	for (one = self->inbox; one; one = one->next)
		if ((!from || one->from == from) && (!to || one->to == to)) {
			sheet counted = {0};
			lay_message(&counted, one, narrow);
			++*messages;
			*bytes += counted.size;
		}
}
