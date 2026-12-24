/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the connections of a program and what it sets for them. */
#include "directory.h"

connection *connection_of(LDAP *ld) { return ld ? CONTAINING_RECORD(ld, connection, public) : NULL; }

/* ---- life ---- */

connection *new_connection(const char *hosts, ULONG port, BOOL secure)
{
	connection *const made = make_room(sizeof *made);
	if (!made)
		return NULL;
	made->references = 1;
	InitializeCriticalSection(&made->lock);
	InitializeCriticalSection(&made->sending);
	InitializeConditionVariable(&made->heard);
	made->socket = INVALID_SOCKET;
	made->public.ld_sb.sb_sd = INVALID_SOCKET;
	made->public.ld_version = LDAP_VERSION2;
	made->public.ld_refhoplimit = 32;
	made->public.ld_options = LDAP_OPT_CHASE_REFERRALS | LDAP_CHASE_SUBORDINATE_REFERRALS | LDAP_CHASE_EXTERNAL_REFERRALS;
	made->public.ld_cldaptries = 4;
	made->public.ld_cldaptimeout = 3;
	made->port = port;
	made->secure = secure;
	made->next_id = 1;
	made->ping_after = 120;
	made->ping_wait = 2000;
	made->ping_limit = 4;
	made->sspi_flags = ISC_REQ_MUTUAL_AUTH | ISC_REQ_SEQUENCE_DETECT | ISC_REQ_INTEGRITY;
	made->signs = TRUE;
	/* The computer itself is the directory for a program that names none. */
	if (!(made->hosts = copy_bytes(hosts && *hosts ? hosts : "localhost", lstrlenA(hosts && *hosts ? hosts : "localhost")))) {
		release_connection(made);
		return NULL;
	}
	return made;
}

void reference_connection(connection *self) { InterlockedIncrement(&self->references); }

static void free_requests(connection *self)
{
	while (self->requests)
		remove_request(self, self->requests);
}

void release_connection(connection *self)
{
	if (InterlockedDecrement(&self->references))
		return;
	while (self->others) {
		connection *const one = self->others;
		self->others = one->next;
		release_connection(one);
	}
	close_wire(self);
	free_requests(self);
	give_back(self->hosts);
	give_back(self->host);
	give_back(self->service);
	give_back(self->domain);
	give_back(self->mechanism);
	give_back(self->matched);
	give_back(self->said);
	give_back(self->extended);
	give_back(self->user);
	if (self->password)
		SecureZeroMemory(self->password, lstrlenA(self->password));
	give_back(self->password);
	give_back(self->identity);
	give_back(self->raw.bytes);
	give_back(self->plain.bytes);
	DeleteCriticalSection(&self->sending);
	DeleteCriticalSection(&self->lock);
	give_back(self);
}

/* ---- opening ---- */
