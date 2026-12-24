/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the options of a connection. */
#include "directory.h"

/* A switch comes as LDAP_OPT_ON, as LDAP_OPT_OFF, or as the address of a number. */
static ULONG switched(const void *value) { return (ULONG_PTR)value <= 1 ? (ULONG)(ULONG_PTR)value : *(const ULONG *)value; }

static ULONG give_text(void *out, const char *text, BOOL narrow)
{
	*(void **)out = text ? from_utf8(text, -1, narrow) : NULL;
	return LDAP_SUCCESS;
}

static ULONG take_text(char **to, const void *value, BOOL narrow)
{
	const void *const text = value ? *(void *const *)value : NULL;
	give_back(*to);
	*to = to_utf8(text, narrow);
	return !text || *to ? LDAP_SUCCESS : LDAP_NO_MEMORY;
}

/* The numbers that nothing but their reading and writing is about. */
static ULONG *number_at(connection *self, int option)
{
	switch (option) {
	case LDAP_OPT_DEREF: return &self->public.ld_deref;
	case LDAP_OPT_SIZELIMIT: return &self->public.ld_sizelimit;
	case LDAP_OPT_TIMELIMIT: return &self->public.ld_timelimit;
	case LDAP_OPT_REFERRAL_HOP_LIMIT: return &self->public.ld_refhoplimit;
	case LDAP_OPT_ERROR_NUMBER: return &self->public.ld_errno;
	case LDAP_OPT_PING_KEEP_ALIVE: return &self->ping_after;
	case LDAP_OPT_PING_WAIT_TIME: return &self->ping_wait;
	case LDAP_OPT_PING_LIMIT: return &self->ping_limit;
	case LDAP_OPT_GETDSNAME_FLAGS: return &self->name_flags;
	case LDAP_OPT_SSPI_FLAGS: return &self->sspi_flags;
	case LDAP_OPT_SEND_TIMEOUT: return &self->send_wait;
	}
	return NULL;
}

static BOOL *switch_at(connection *self, int option)
{
	switch (option) {
	case LDAP_OPT_SIGN: return &self->signs;
	case LDAP_OPT_ENCRYPT: return &self->seals;
	case LDAP_OPT_AREC_EXCLUSIVE: return &self->only_address;
	case LDAP_OPT_TCP_KEEPALIVE: return &self->keeps_alive;
	case LDAP_OPT_FAST_CONCURRENT_BIND: return &self->quick_bind;
	case LDAP_OPT_REF_DEREF_CONN_PER_MSG: return &self->per_message;
	case LDAP_OPT_PROMPT_CREDENTIALS: return &self->prompts;
	}
	return NULL;
}

static ULONG give_library(LDAPAPIInfoW *out, BOOL narrow)
{
	if (out->ldapai_info_version != LDAP_API_INFO_VERSION) {
		out->ldapai_info_version = LDAP_API_INFO_VERSION;
		return LDAP_UNWILLING_TO_PERFORM;
	}
	out->ldapai_api_version = LDAP_API_VERSION;
	out->ldapai_protocol_version = LDAP_VERSION_MAX;
	out->ldapai_vendor_version = LDAP_VENDOR_VERSION;
	out->ldapai_vendor_name = from_utf8(LDAP_VENDOR_NAME, -1, narrow);
	out->ldapai_extensions = make_room(2 * sizeof(void *));
	if (out->ldapai_extensions)
		out->ldapai_extensions[0] = from_utf8("VIRTUAL_LIST_VIEW", -1, narrow);
	return LDAP_SUCCESS;
}

static ULONG give_feature(LDAPAPIFeatureInfoW *out, BOOL narrow)
{
	char *const name = to_utf8(out->ldapaif_name, narrow);
	const BOOL known = name && !lstrcmpA(name, "VIRTUAL_LIST_VIEW");
	give_back(name);
	if (out->ldapaif_info_version != LDAP_FEATURE_INFO_VERSION) {
		out->ldapaif_info_version = LDAP_FEATURE_INFO_VERSION;
		return LDAP_UNWILLING_TO_PERFORM;
	}
	out->ldapaif_version = known ? LDAP_API_FEATURE_VIRTUAL_LIST_VIEW : 0;
	return known ? LDAP_SUCCESS : LDAP_NOT_SUPPORTED;
}
