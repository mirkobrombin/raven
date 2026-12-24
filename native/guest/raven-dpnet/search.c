/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: how sessions are found, [MC-DPLHP]. */
#include "session.h"

enum { ASKS_WHO_HOSTS = 2, HOSTS_HERE = 3, WITH_APPLICATION = 1, WITHOUT_APPLICATION = 2 };

#pragma pack(push, 1)
typedef struct {
	BYTE zero, command;
	WORD number;
	BYTE kind;
	GUID application;
} question;
#pragma pack(pop)

/* ---- asking ---- */

static void ask(session *self, search *one, DWORD now)
{
	const BOOL any = same(&one->application, &GUID_NULL);
	const question head = {0, ASKS_WHO_HOSTS, one->number, any ? WITHOUT_APPLICATION : WITH_APPLICATION, one->application};
	const DWORD ahead = any ? FIELD_OFFSET(question, application) : sizeof head;
	BYTE *const packet = make_room(ahead + one->size + 1);
	if (packet) {
		memcpy(packet, &head, ahead);
		memcpy(packet + ahead, one->data, one->size);
		send_datagram(self, &one->there, packet, ahead + one->size);
		give_back(packet);
	}
	one->sent[one->number & 15] = now;
	/* The low four bits count the questions, and the others name the search. */
	one->number = (one->number & ~15) | ((one->number + 1) & 15);
}

void end_search(session *self, search *gone, HRESULT status)
{
	search **place = &self->searches;
	operation *const what = gone->what;
	while (*place && *place != gone)
		place = &(*place)->next;
	if (*place)
		*place = gone->next;
	give_back(gone->data);
	give_back(gone);
	end_operation(self, what, status);
}

void tend_searches(session *self, DWORD now, DWORD *wait)
{
	search *one = self->searches;
	while (one) {
		search *const next = one->next;
		if ((LONG)(now - one->due) >= 0) {
			if (!one->left && !one->forever) {
				/* The last answers had their time. */
				if (!one->endless)
					end_search(self, one, DPN_OK);
				one = next;
				continue;
			}
			ask(self, one, now);
			if (!one->forever)
				--one->left;
			one->due = now + (one->left || one->forever ? one->pause : one->patience);
		}
		if ((one->left || one->forever || !one->endless) && one->due - now < *wait)
			*wait = one->due - now;
		one = next;
	}
}

static void after_response(session *self, telling *one, HRESULT answer)
{
	(void)self, (void)answer;
	if (one->what.response.pAddressSender)
		IDirectPlay8Address_Release(one->what.response.pAddressSender);
	if (one->what.response.pAddressDevice)
		IDirectPlay8Address_Release(one->what.response.pAddressDevice);
	drop_description(&one->about);
}

void hear_response(session *self, const SOCKADDR_IN *from, const BYTE *bytes, DWORD size)
{
	const view what = {bytes, size};
	const DWORD now = GetTickCount();
	const BYTE *reply;
	DWORD reply_size;
	const search *found;
	telling *one;
	WORD number;
	if (size < 12 + DESCRIPTION_SIZE)
		return;
	memcpy(&number, bytes + 2, sizeof number);
	for (found = self->searches; found && (found->number & ~15) != (number & ~15); found = found->next)
		;
	if (!found || !piece_at(&what, 4, &reply, &reply_size) || !(one = new_telling(DPN_MSGID_ENUM_HOSTS_RESPONSE, sizeof one->what.response)))
		return;
	if (!read_description(&what, 12, &one->about) || (!same(&found->application, &GUID_NULL) && !same(&found->application, &one->about.guidApplication))) {
		drop_description(&one->about);
		give_back(one);
		return;
	}
	one->bytes = copy_bytes(reply, reply_size);
	one->after = after_response;
	one->what.response.pAddressSender = address_of(from);
	one->what.response.pAddressDevice = address_of(&self->here);
	one->what.response.pApplicationDescription = &one->about;
	one->what.response.pvResponseData = one->bytes;
	one->what.response.dwResponseDataSize = one->bytes ? reply_size : 0;
	one->what.response.pvUserContext = found->context;
	one->what.response.dwRoundTripLatencyMS = now - found->sent[number & 15];
	tell(self, one);
}

/* ---- answering ---- */

/* The program answered, with data of its own or not. */
static void after_query(session *self, telling *one, HRESULT answer)
{
	void *const reply = one->what.query.pvResponseData;
	const DWORD size = reply ? min(one->what.query.dwResponseDataSize, one->what.query.dwMaxResponseDataSize) : 0;
	const WORD number = (WORD)one->number;
	DWORD holes[3], hole;
	letter made;
	if (one->what.query.pAddressSender)
		IDirectPlay8Address_Release(one->what.query.pAddressSender);
	if (one->what.query.pAddressDevice)
		IDirectPlay8Address_Release(one->what.query.pAddressDevice);
	if (answer == DPN_OK && is_hosting(self) && self->state == HOSTS) {
		self->about.dwCurrentPlayers = count_players(self);
		start_letter(&made, HOSTS_HERE << 8 | (DWORD)number << 16);
		hole = put_hole(&made);
		put_description(self, &made, holes);
		fill_description(self, &made, holes, FALSE);
		fill_hole(&made, hole, reply, size);
		if (!made.failed)
			send_datagram(self, &one->there, made.bytes, made.size);
		drop_letter(&made);
	}
	send_back(self, reply, one->what.query.pvResponseContext, DPN_OK);
}

void hear_query(session *self, const SOCKADDR_IN *from, const BYTE *bytes, DWORD size)
{
	question head;
	DWORD ahead = FIELD_OFFSET(question, application);
	telling *one;
	if (self->state != HOSTS || self->about.dwFlags & DPNSESSION_NOENUMS || size < ahead)
		return;
	memcpy(&head, bytes, ahead);
	if (head.kind == WITH_APPLICATION) {
		if (size < sizeof head)
			return;
		memcpy(&head, bytes, sizeof head);
		ahead = sizeof head;
		if (!same(&head.application, &self->about.guidApplication))
			return;
	} else if (head.kind != WITHOUT_APPLICATION)
		return;
	if (!(one = new_telling(DPN_MSGID_ENUM_HOSTS_QUERY, sizeof one->what.query)))
		return;
	one->bytes = copy_bytes(bytes + ahead, size - ahead);
	one->number = head.number;
	one->there = *from;
	one->after = after_query;
	one->what.query.pAddressSender = address_of(from);
	one->what.query.pAddressDevice = address_of(&self->here);
	one->what.query.pvReceivedData = one->bytes;
	one->what.query.dwReceivedDataSize = one->bytes ? size - ahead : 0;
	one->what.query.dwMaxResponseDataSize = self->provider.dwMaxEnumPayloadSize;
	tell(self, one);
}
