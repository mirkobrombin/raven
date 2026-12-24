/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: telling a directory who asks. */
#include "directory.h"

/* ---- one step ---- */

/* The answer of a bind has the step of the server after its texts. */
static struct berval *step_of(connection *self, LDAPMessage *answer)
{
	part rest, found;
	BYTE tag;
	if (!answer || answer->lm_msgtype != LDAP_RES_BIND || read_result(self, message_of(answer), &rest) == LDAP_DECODING_ERROR)
		return NULL;
	while (next_part(&rest, &tag, &found))
		if (tag == 0x87)
			return value_of(&found);
	return NULL;
}

static ULONG ask_simple(connection *self, const char *user, const void *password, DWORD size, void *const *controls, BOOL narrow, ULONG *id)
{
	draft what;
	const ULONG status = begin_request(self, &what, (BYTE)LDAP_BIND_CMD);
	if (status)
		return status;
	put_number(&what.to, INTEGER_TAG, self->public.ld_version);
	put_text(&what.to, OCTETS_TAG, user);
	put_bytes(&what.to, 0x80, password, size);
	return send_request(self, &what, controls, narrow, id);
}

/* Only the third version of LDAP has these. */
static ULONG ask_step(connection *self, const char *user, const char *mechanism, const struct berval *step, void *const *controls, BOOL narrow, ULONG *id)
{
	draft what;
	DWORD list;
	const ULONG status = begin_request(self, &what, (BYTE)LDAP_BIND_CMD);
	if (status)
		return status;
	put_number(&what.to, INTEGER_TAG, LDAP_VERSION3);
	put_text(&what.to, OCTETS_TAG, user);
	list = begin(&what.to, 0xa3);
	put_text(&what.to, OCTETS_TAG, mechanism);
	if (step)
		put_bytes(&what.to, OCTETS_TAG, step->bv_val, step->bv_len);
	end(&what.to, list);
	return send_request(self, &what, controls, narrow, id);
}

/* ---- the accounts of Windows ---- */

/* The parts of an account behind one another in one block, in UTF-16. */
static SEC_WINNT_AUTH_IDENTITY_W *keep_identity(const SEC_WINNT_AUTH_IDENTITY_W *from)
{
	const BOOL narrow = !(from->Flags & SEC_WINNT_AUTH_IDENTITY_UNICODE);
	const void *const texts[3] = {from->User, from->Domain, from->Password};
	const DWORD sizes[3] = {(DWORD)from->UserLength, (DWORD)from->DomainLength, (DWORD)from->PasswordLength};
	SEC_WINNT_AUTH_IDENTITY_W *const made = make_room(sizeof *made + (sizes[0] + sizes[1] + sizes[2] + 3) * 2 * sizeof(WCHAR));
	WCHAR *at;
	int index;
	if (!made)
		return NULL;
	at = (WCHAR *)(made + 1);
	for (index = 0; index < 3; ++index) {
		DWORD size = sizes[index];
		if (texts[index] && narrow)
			size = MultiByteToWideChar(CP_ACP, 0, texts[index], size, at, size * 2);
		else if (texts[index])
			memcpy(at, texts[index], size * sizeof(WCHAR));
		if (texts[index] && index == 0)
			made->User = at, made->UserLength = size;
		else if (texts[index] && index == 1)
			made->Domain = at, made->DomainLength = size;
		else if (texts[index])
			made->Password = at, made->PasswordLength = size;
		at += size + 1;
	}
	made->Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
	return made;
}

/* What the two sides agreed on holds for all that follows. TLS protects it well enough by itself. */
static ULONG use_signature(connection *self, ULONG agreed)
{
	security *const by = &self->signature;
	SecPkgContext_Sizes sizes;
	if (self->tls.works || !(agreed & (ISC_RET_INTEGRITY | ISC_RET_CONFIDENTIALITY)) || !(self->signs || self->seals))
		return LDAP_SUCCESS;
	if (QueryContextAttributesW(&by->context, SECPKG_ATTR_SIZES, &sizes) != SEC_E_OK)
		return LDAP_LOCAL_ERROR;
	by->seals = self->seals && agreed & ISC_RET_CONFIDENTIALITY;
	by->trailer = by->seals ? sizes.cbSecurityTrailer : sizes.cbMaxSignature;
	by->most = 0xfff0;
	by->works = TRUE;
	return LDAP_SUCCESS;
}

static ULONG bind_with_account(connection *self, const char *user, const SEC_WINNT_AUTH_IDENTITY_W *identity, const WCHAR *package)
{
	const ULONG wanted = self->sspi_flags | ISC_REQ_ALLOCATE_MEMORY | (self->signs ? ISC_REQ_INTEGRITY : 0) | (self->seals ? ISC_REQ_CONFIDENTIALITY : 0);
	security *const by = &self->signature;
	WCHAR target[300] = L"ldap/", *host;
	SECURITY_STATUS state = SEC_I_CONTINUE_NEEDED;
	struct berval *heard = NULL;
	ULONG status = LDAP_SUCCESS, agreed = 0;
	TimeStamp until;
	end_security(by);
	if (!(host = from_utf8(self->host ? self->host : "", -1, FALSE)))
		return LDAP_NO_MEMORY;
	if (lstrlenW(host) < 290)
		lstrcatW(target, host);
	give_back(host);
	if (AcquireCredentialsHandleW(NULL, (WCHAR *)package, SECPKG_CRED_OUTBOUND, NULL, (void *)identity, NULL, NULL, &by->credentials, &until) != SEC_E_OK)
		return LDAP_AUTH_UNKNOWN;
	by->has_credentials = TRUE;
	do {
		SecBuffer in = {heard ? heard->bv_len : 0, SECBUFFER_TOKEN, heard ? heard->bv_val : NULL}, out = {0, SECBUFFER_TOKEN, NULL};
		SecBufferDesc from = {SECBUFFER_VERSION, 1, &in}, to = {SECBUFFER_VERSION, 1, &out};
		LDAPMessage *answer = NULL;
		ULONG id = 0;
		state = InitializeSecurityContextW(&by->credentials, by->has_context ? &by->context : NULL, target, wanted, 0, SECURITY_NETWORK_DREP,
			heard ? &from : NULL, 0, &by->context, &to, &agreed, &until);
		ber_bvfree(heard);
		heard = NULL;
		if (state == SEC_I_COMPLETE_NEEDED || state == SEC_I_COMPLETE_AND_CONTINUE) {
			CompleteAuthToken(&by->context, &to);
			state = state == SEC_I_COMPLETE_NEEDED ? SEC_E_OK : SEC_I_CONTINUE_NEEDED;
		}
		if (state != SEC_E_OK && state != SEC_I_CONTINUE_NEEDED) {
			status = state == SEC_E_LOGON_DENIED || state == SEC_E_NO_CREDENTIALS ? LDAP_INVALID_CREDENTIALS : LDAP_LOCAL_ERROR;
			break;
		}
		by->has_context = TRUE;
		if (out.cbBuffer) {
			const struct berval said = {out.cbBuffer, out.pvBuffer};
			status = finish_request(self, ask_step(self, user, "GSS-SPNEGO", &said, NULL, FALSE, &id), &id, &answer);
			heard = step_of(self, answer);
			ldap_msgfree(answer);
		} else {
			status = LDAP_SUCCESS;
		}
		if (out.pvBuffer)
			FreeContextBuffer(out.pvBuffer);
		/* The server may be done before this side has read its last step. */
	} while (status == LDAP_SASL_BIND_IN_PROGRESS || (!status && state == SEC_I_CONTINUE_NEEDED && heard));
	ber_bvfree(heard);
	if (!status)
		status = use_signature(self, agreed);
	if (status)
		end_security(by);
	return status;
}

/* ---- all ways ---- */

static void remember_account(connection *self, const char *user, const char *password, ULONG method, const SEC_WINNT_AUTH_IDENTITY_W *identity)
{
	char *const kept_user = user ? copy_bytes(user, lstrlenA(user)) : NULL, *const kept_password = password ? copy_bytes(password, lstrlenA(password)) : NULL;
	SEC_WINNT_AUTH_IDENTITY_W *const kept = identity ? keep_identity(identity) : NULL;
	if (self->password)
		SecureZeroMemory(self->password, lstrlenA(self->password));
	give_back(self->user);
	give_back(self->password);
	give_back(self->identity);
	self->user = kept_user;
	self->password = kept_password;
	self->identity = kept;
	self->method = method;
	self->bound = TRUE;
}
