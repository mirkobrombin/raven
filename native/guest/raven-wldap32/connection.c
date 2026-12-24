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

static LDAP *open_connection(const void *hosts, BOOL narrow, ULONG port, BOOL secure, BOOL datagrams, BOOL now)
{
	char *const text = to_utf8(hosts, narrow);
	connection *const made = new_connection(text, port, secure);
	ULONG status = LDAP_NO_MEMORY;
	give_back(text);
	if (made) {
		made->datagrams = datagrams;
		status = now ? open_wire(made, INFINITE) : LDAP_SUCCESS;
	}
	set_last_error(status);
	if (status && made) {
		release_connection(made);
		return NULL;
	}
	return made ? &made->public : NULL;
}

LDAP *__cdecl ldap_initW(const PWCHAR host, ULONG port) { return open_connection(host, FALSE, port, FALSE, FALSE, FALSE); }
LDAP *__cdecl ldap_initA(const PCHAR host, ULONG port) { return open_connection(host, TRUE, port, FALSE, FALSE, FALSE); }
LDAP *__cdecl ldap_openW(const PWCHAR host, ULONG port) { return open_connection(host, FALSE, port, FALSE, FALSE, TRUE); }
LDAP *__cdecl ldap_openA(const PCHAR host, ULONG port) { return open_connection(host, TRUE, port, FALSE, FALSE, TRUE); }
LDAP *__cdecl ldap_sslinitW(PWCHAR host, ULONG port, int secure) { return open_connection(host, FALSE, port, secure != 0, FALSE, FALSE); }
LDAP *__cdecl ldap_sslinitA(PCHAR host, ULONG port, int secure) { return open_connection(host, TRUE, port, secure != 0, FALSE, FALSE); }
LDAP *__cdecl cldap_openW(PWCHAR host, ULONG port) { return open_connection(host, FALSE, port, FALSE, TRUE, TRUE); }
LDAP *__cdecl cldap_openA(PCHAR host, ULONG port) { return open_connection(host, TRUE, port, FALSE, TRUE, TRUE); }

static DWORD wait_of(const struct l_timeval *timeout) { return timeout ? (DWORD)timeout->tv_sec * 1000 + (DWORD)timeout->tv_usec / 1000 : INFINITE; }

ULONG __cdecl ldap_connect(LDAP *ld, struct l_timeval *timeout)
{
	connection *const self = connection_of(ld);
	return self ? report(self, self->connected ? LDAP_SUCCESS : open_wire(self, wait_of(timeout))) : LDAP_PARAM_ERROR;
}

ULONG __cdecl ldap_unbind(LDAP *ld)
{
	connection *const self = connection_of(ld);
	if (!self)
		return LDAP_PARAM_ERROR;
	if (self->connected && !self->lost) {
		draft what;
		if (!begin_request(self, &what, (BYTE)LDAP_UNBIND_CMD)) {
			put_bytes(&what.to, (BYTE)LDAP_UNBIND_CMD, NULL, 0);
			send_request(self, &what, NULL, FALSE, NULL);
		}
	}
	release_connection(self);
	set_last_error(LDAP_SUCCESS);
	return LDAP_SUCCESS;
}

ULONG __cdecl ldap_unbind_s(LDAP *ld) { return ldap_unbind(ld); }

/* ---- TLS over a connection that is open ---- */

static ULONG begin_tls(LDAP *ld, ULONG *server, LDAPMessage **result, void *const *controls, BOOL narrow)
{
	connection *const self = connection_of(ld);
	LDAPMessage *answer = NULL;
	draft what;
	ULONG status, id = 0;
	if (result)
		*result = NULL;
	if (server)
		*server = LDAP_SUCCESS;
	if (!self)
		return LDAP_PARAM_ERROR;
	if (self->tls.works || self->signature.works)
		return report(self, LDAP_OPERATIONS_ERROR);
	if (!(status = begin_request(self, &what, (BYTE)LDAP_EXTENDED_CMD))) {
		put_text(&what.to, 0x80, LDAP_START_TLS_OID);
		status = send_request(self, &what, controls, narrow, &id);
	}
	status = finish_request(self, status, &id, &answer);
	if (status && server && answer) {
		*server = status;
		status = LDAP_OTHER;
	}
	if (!status)
		status = start_tls(self, INFINITE);
	if (result)
		*result = answer;
	else
		ldap_msgfree(answer);
	return report(self, status);
}

ULONG __cdecl ldap_start_tls_sW(PLDAP ld, PULONG server, LDAPMessage **result, PLDAPControlW *controls, PLDAPControlW *own)
{
	(void)own;
	return begin_tls(ld, server, result, (void **)controls, FALSE);
}

ULONG __cdecl ldap_start_tls_sA(PLDAP ld, PULONG server, LDAPMessage **result, PLDAPControlA *controls, PLDAPControlA *own)
{
	(void)own;
	return begin_tls(ld, server, result, (void **)controls, TRUE);
}

/* A server goes on in the clear only over another connection. */
BOOLEAN __cdecl ldap_stop_tls_s(PLDAP ld)
{
	connection *const self = connection_of(ld);
	BOOL again;
	if (!self || !self->tls.works || self->secure)
		return FALSE;
	EnterCriticalSection(&self->lock);
	again = !self->requests;
	LeaveCriticalSection(&self->lock);
	if (!again)
		return FALSE;
	close_wire(self);
	return open_wire(self, INFINITE) == LDAP_SUCCESS;
}

/* ---- the library ---- */

ULONG __cdecl ldap_startup(PLDAP_VERSION_INFO version, HANDLE *instance)
{
	if (instance)
		*instance = NULL;
	if (!version || version->lv_size != sizeof *version)
		return LDAP_PARAM_ERROR;
	version->lv_major = 5;
	version->lv_minor = 1;
	return LDAP_SUCCESS;
}

ULONG __cdecl ldap_cleanup(HANDLE instance)
{
	(void)instance;
	return LDAP_SUCCESS;
}

ULONG __cdecl ldap_set_dbg_flags(ULONG flags)
{
	(void)flags;
	return LDAP_SUCCESS;
}

void __cdecl ldap_set_dbg_routine(DBGPRINT routine) { (void)routine; }
