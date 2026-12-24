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
