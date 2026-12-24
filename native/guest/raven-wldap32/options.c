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

static ULONG get_option(connection *self, int option, void *out, BOOL narrow)
{
	const ULONG *const number = number_at(self, option);
	const BOOL *const flag = switch_at(self, option);
	if (number || flag) {
		*(ULONG *)out = number ? *number : (ULONG)*flag;
		return LDAP_SUCCESS;
	}
	switch (option) {
	case LDAP_OPT_API_INFO: return give_library(out, narrow);
	case LDAP_OPT_API_FEATURE_INFO: return give_feature(out, narrow);
	case LDAP_OPT_DESC: *(SOCKET *)out = self->socket; return LDAP_SUCCESS;
	case LDAP_OPT_VERSION: *(ULONG *)out = self->public.ld_version; return LDAP_SUCCESS;
	case LDAP_OPT_REFERRALS: *(ULONG *)out = (self->public.ld_options & LDAP_OPT_CHASE_REFERRALS) != 0; return LDAP_SUCCESS;
	case LDAP_OPT_RESTART:
	case LDAP_OPT_AUTO_RECONNECT: *(ULONG *)out = TRUE; return LDAP_SUCCESS;
	case LDAP_OPT_SSL: *(ULONG *)out = self->secure || self->tls.works; return LDAP_SUCCESS;
	case LDAP_OPT_HOST_REACHABLE: *(ULONG *)out = self->connected && !self->lost; return LDAP_SUCCESS;
	case LDAP_OPT_ROOTDSE_CACHE: *(ULONG *)out = FALSE; return LDAP_SUCCESS;
	case LDAP_OPT_HOST_NAME: return give_text(out, self->host ? self->host : self->hosts, narrow);
	case LDAP_OPT_ERROR_STRING: return give_text(out, self->said ? self->said : ldap_err2stringA(self->public.ld_errno), narrow);
	case LDAP_OPT_SERVER_ERROR: return give_text(out, self->said, narrow);
	case LDAP_OPT_DNSDOMAIN_NAME: return give_text(out, self->domain, narrow);
	case LDAP_OPT_SASL_METHOD: return give_text(out, self->mechanism ? self->mechanism : "GSS-SPNEGO", narrow);
	/* The number that Windows writes at the head of its texts, as "80090308: LdapErr: ...". */
	case LDAP_OPT_SERVER_EXT_ERROR: {
		const char *at = self->said;
		ULONG value = 0;
		for (; at && *at && *at != ':'; ++at)
			value = value << 4 | (*at <= '9' ? *at - '0' : (*at | 32) - 'a' + 10);
		*(ULONG *)out = value;
		return LDAP_SUCCESS;
	}
	case LDAP_OPT_SSL_INFO:
		return self->tls.works && QueryContextAttributesW(&self->tls.context, SECPKG_ATTR_CONNECTION_INFO, out) == SEC_E_OK ? LDAP_SUCCESS : LDAP_UNAVAILABLE;
	case LDAP_OPT_SECURITY_CONTEXT:
		if (!self->signature.has_context)
			return LDAP_UNAVAILABLE;
		*(CtxtHandle *)out = self->signature.context;
		return LDAP_SUCCESS;
	case LDAP_OPT_CLIENT_CERTIFICATE: *(QUERYCLIENTCERT **)out = self->asks_certificate; return LDAP_SUCCESS;
	case LDAP_OPT_SERVER_CERTIFICATE: *(VERIFYSERVERCERT **)out = self->checks_certificate; return LDAP_SUCCESS;
	case LDAP_OPT_REFERRAL_CALLBACK: *(LDAP_REFERRAL_CALLBACK *)out = self->callbacks; return LDAP_SUCCESS;
	}
	return LDAP_PARAM_ERROR;
}

static ULONG set_references(connection *self, const void *value)
{
	const ULONG chosen = switched(value), all = LDAP_CHASE_SUBORDINATE_REFERRALS | LDAP_CHASE_EXTERNAL_REFERRALS;
	self->public.ld_options &= ~(LDAP_OPT_CHASE_REFERRALS | all);
	if (chosen)
		self->public.ld_options |= LDAP_OPT_CHASE_REFERRALS | (chosen & all ? chosen & all : all);
	return LDAP_SUCCESS;
}

static ULONG set_option(connection *self, int option, const void *value, BOOL narrow)
{
	ULONG *const number = number_at(self, option);
	BOOL *const flag = switch_at(self, option);
	if (flag) {
		/* What a bind agreed on stays as it is. */
		if ((option == LDAP_OPT_SIGN || option == LDAP_OPT_ENCRYPT) && self->signature.works)
			return LDAP_UNWILLING_TO_PERFORM;
		*flag = switched(value) != 0;
		return LDAP_SUCCESS;
	}
	if (option == LDAP_OPT_REFERRALS)
		return set_references(self, value);
	if (option == LDAP_OPT_SSL) {
		if (self->connected && switched(value) && !self->tls.works)
			return start_tls(self, INFINITE);
		self->secure = switched(value) != 0;
		return LDAP_SUCCESS;
	}
	switch (option) {
	case LDAP_OPT_RESTART:
	case LDAP_OPT_AUTO_RECONNECT:
	case LDAP_OPT_ROOTDSE_CACHE: return LDAP_SUCCESS;
	case LDAP_OPT_CLIENT_CERTIFICATE: self->asks_certificate = (QUERYCLIENTCERT *)value; return LDAP_SUCCESS;
	case LDAP_OPT_SERVER_CERTIFICATE: self->checks_certificate = (VERIFYSERVERCERT *)value; return LDAP_SUCCESS;
	case LDAP_OPT_SERVER_ERROR: return take_text(&self->said, value, narrow);
	case LDAP_OPT_ERROR_STRING: return take_text(&self->said, value, narrow);
	case LDAP_OPT_DNSDOMAIN_NAME: return take_text(&self->domain, value, narrow);
	case LDAP_OPT_SASL_METHOD: return take_text(&self->mechanism, value, narrow);
	case LDAP_OPT_HOST_NAME: return self->connected ? LDAP_UNWILLING_TO_PERFORM : take_text(&self->hosts, value, narrow);
	}
	if (!value)
		return LDAP_PARAM_ERROR;
	if (option == LDAP_OPT_VERSION) {
		const ULONG version = *(const ULONG *)value;
		if (version != LDAP_VERSION2 && version != LDAP_VERSION3)
			return LDAP_PARAM_ERROR;
		self->public.ld_version = version;
		return LDAP_SUCCESS;
	}
	if (option == LDAP_OPT_REFERRAL_CALLBACK) {
		if (((const LDAP_REFERRAL_CALLBACK *)value)->SizeOfCallbacks < sizeof self->callbacks)
			return LDAP_PARAM_ERROR;
		self->callbacks = *(const LDAP_REFERRAL_CALLBACK *)value;
		return LDAP_SUCCESS;
	}
	if (!number)
		return LDAP_PARAM_ERROR;
	*number = *(const ULONG *)value;
	return LDAP_SUCCESS;
}

ULONG __cdecl ldap_get_optionW(LDAP *ld, int option, void *out) { return ld && out ? get_option(connection_of(ld), option, out, FALSE) : LDAP_PARAM_ERROR; }
ULONG __cdecl ldap_get_optionA(LDAP *ld, int option, void *out) { return ld && out ? get_option(connection_of(ld), option, out, TRUE) : LDAP_PARAM_ERROR; }
ULONG __cdecl ldap_set_optionW(LDAP *ld, int option, const void *value) { return ld ? set_option(connection_of(ld), option, value, FALSE) : LDAP_PARAM_ERROR; }
ULONG __cdecl ldap_set_optionA(LDAP *ld, int option, const void *value) { return ld ? set_option(connection_of(ld), option, value, TRUE) : LDAP_PARAM_ERROR; }
