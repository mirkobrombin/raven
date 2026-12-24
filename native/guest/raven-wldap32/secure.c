/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: TLS through Schannel, and the signatures and the sealing that a bind with SSPI agrees on. */
#include "directory.h"

void end_security(security *self)
{
	if (self->has_context)
		DeleteSecurityContext(&self->context);
	if (self->has_credentials)
		FreeCredentialsHandle(&self->credentials);
	memset(self, 0, sizeof *self);
}

/* ---- TLS ---- */

static ULONG tls_credentials(connection *self, PCCERT_CONTEXT certificate)
{
	SCHANNEL_CRED about = {.dwVersion = SCHANNEL_CRED_VERSION, .cCreds = certificate ? 1 : 0, .paCred = certificate ? &certificate : NULL};
	TimeStamp until;
	about.dwFlags = SCH_CRED_NO_DEFAULT_CREDS | (self->checks_certificate ? SCH_CRED_MANUAL_CRED_VALIDATION : SCH_CRED_AUTO_CRED_VALIDATION);
	if (self->tls.has_credentials)
		FreeCredentialsHandle(&self->tls.credentials);
	self->tls.has_credentials = AcquireCredentialsHandleW(NULL, (WCHAR *)UNISP_NAME_W, SECPKG_CRED_OUTBOUND, NULL, &about, NULL, NULL,
		&self->tls.credentials, &until) == SEC_E_OK;
	return self->tls.has_credentials ? LDAP_SUCCESS : LDAP_LOCAL_ERROR;
}

/* The server wants to know the client: the program may have a certificate for it. */
static ULONG give_certificate(connection *self)
{
	SecPkgContext_IssuerListInfoEx issuers = {0};
	PCCERT_CONTEXT certificate = NULL;
	QueryContextAttributesW(&self->tls.context, SECPKG_ATTR_ISSUER_LIST_EX, &issuers);
	if (!self->asks_certificate(&self->public, &issuers, &certificate) || !certificate)
		return LDAP_CONNECT_ERROR;
	return tls_credentials(self, certificate);
}

static ULONG check_certificate(connection *self)
{
	PCCERT_CONTEXT certificate = NULL;
	if (!self->checks_certificate)
		return LDAP_SUCCESS;
	if (QueryContextAttributesW(&self->tls.context, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &certificate) != SEC_E_OK)
		return LDAP_CONNECT_ERROR;
	return self->checks_certificate(&self->public, certificate) ? LDAP_SUCCESS : LDAP_CONNECT_ERROR;
}
