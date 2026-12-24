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
