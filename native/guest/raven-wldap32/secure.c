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

ULONG start_tls(connection *self, DWORD wait)
{
	const DWORD flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM |
		ISC_REQ_USE_SUPPLIED_CREDS;
	WCHAR *const name = from_utf8(self->host, -1, FALSE);
	SecPkgContext_StreamSizes sizes;
	SECURITY_STATUS state = SEC_I_CONTINUE_NEEDED;
	ULONG status = name ? tls_credentials(self, NULL) : LDAP_NO_MEMORY;
	BOOL asked = FALSE;
	self->raw.size = 0;
	while (!status && (state == SEC_I_CONTINUE_NEEDED || state == SEC_E_INCOMPLETE_MESSAGE || state == SEC_I_INCOMPLETE_CREDENTIALS)) {
		SecBuffer in[2] = {{self->raw.size, SECBUFFER_TOKEN, self->raw.bytes}, {0, SECBUFFER_EMPTY, NULL}}, out[1] = {{0, SECBUFFER_TOKEN, NULL}};
		SecBufferDesc from = {SECBUFFER_VERSION, 2, in}, to = {SECBUFFER_VERSION, 1, out};
		ULONG given;
		TimeStamp until;
		if (self->tls.has_context && state != SEC_I_INCOMPLETE_CREDENTIALS && (!self->raw.size || state == SEC_E_INCOMPLETE_MESSAGE)) {
			if ((status = receive_some(self, &self->raw, wait)))
				break;
			in[0].cbBuffer = self->raw.size;
			in[0].pvBuffer = self->raw.bytes;
		}
		state = InitializeSecurityContextW(&self->tls.credentials, self->tls.has_context ? &self->tls.context : NULL, name, flags, 0, 0,
			self->tls.has_context ? &from : NULL, 0, &self->tls.context, &to, &given, &until);
		if (state == SEC_E_OK || state == SEC_I_CONTINUE_NEEDED || state == SEC_I_INCOMPLETE_CREDENTIALS)
			self->tls.has_context = TRUE;
		if (out[0].pvBuffer) {
			if (out[0].cbBuffer && state != SEC_E_INCOMPLETE_MESSAGE)
				status = send_all(self, out[0].pvBuffer, out[0].cbBuffer);
			FreeContextBuffer(out[0].pvBuffer);
		}
		if (state == SEC_I_INCOMPLETE_CREDENTIALS) {
			if (asked || !self->asks_certificate)
				status = asked ? LDAP_CONNECT_ERROR : tls_credentials(self, NULL);
			else
				status = give_certificate(self);
			asked = TRUE;
		} else if (state != SEC_E_INCOMPLETE_MESSAGE) {
			drop_bytes(&self->raw, self->raw.size - (in[1].BufferType == SECBUFFER_EXTRA ? min(in[1].cbBuffer, self->raw.size) : 0));
		}
	}
	give_back(name);
	if (!status && state != SEC_E_OK)
		status = LDAP_CONNECT_ERROR;
	if (!status)
		status = check_certificate(self);
	if (!status && QueryContextAttributesW(&self->tls.context, SECPKG_ATTR_STREAM_SIZES, &sizes) != SEC_E_OK)
		status = LDAP_LOCAL_ERROR;
	if (status) {
		end_security(&self->tls);
		return status == LDAP_TIMEOUT ? LDAP_SERVER_DOWN : status;
	}
	self->tls.header = sizes.cbHeader;
	self->tls.trailer = sizes.cbTrailer;
	self->tls.most = sizes.cbMaximumMessage;
	self->tls.works = TRUE;
	return LDAP_SUCCESS;
}

static ULONG protect_tls(connection *self, const BYTE *bytes, DWORD size)
{
	security *const by = &self->tls;
	BYTE *const piece = make_room((SIZE_T)by->header + by->most + by->trailer);
	ULONG status = piece ? LDAP_SUCCESS : LDAP_NO_MEMORY;
	while (!status && size) {
		const DWORD now = min(size, by->most);
		SecBuffer parts[4] = {{by->header, SECBUFFER_STREAM_HEADER, piece}, {now, SECBUFFER_DATA, piece + by->header},
			{by->trailer, SECBUFFER_STREAM_TRAILER, piece + by->header + now}, {0, SECBUFFER_EMPTY, NULL}};
		SecBufferDesc all = {SECBUFFER_VERSION, 4, parts};
		memcpy(piece + by->header, bytes, now);
		status = EncryptMessage(&by->context, 0, &all, 0) == SEC_E_OK ?
			send_all(self, piece, parts[0].cbBuffer + parts[1].cbBuffer + parts[2].cbBuffer) : LDAP_ENCODING_ERROR;
		bytes += now;
		size -= now;
	}
	give_back(piece);
	return status;
}

static ULONG unprotect_tls(connection *self, security *by, pile *from, pile *to)
{
	while (from->size) {
		SecBuffer parts[4] = {{from->size, SECBUFFER_DATA, from->bytes}, {0, SECBUFFER_EMPTY, NULL}, {0, SECBUFFER_EMPTY, NULL}, {0, SECBUFFER_EMPTY, NULL}};
		SecBufferDesc all = {SECBUFFER_VERSION, 4, parts};
		const SECURITY_STATUS state = DecryptMessage(&by->context, &all, 0, NULL);
		DWORD left = 0;
		int index;
		(void)self;
		if (state == SEC_E_INCOMPLETE_MESSAGE)
			return LDAP_SUCCESS;
		if (state != SEC_E_OK && state != SEC_I_RENEGOTIATE)
			return state == SEC_I_CONTEXT_EXPIRED ? LDAP_SERVER_DOWN : LDAP_DECODING_ERROR;
		for (index = 0; index < 4; ++index)
			if (parts[index].BufferType == SECBUFFER_DATA && !add_bytes(to, parts[index].pvBuffer, parts[index].cbBuffer))
				return LDAP_NO_MEMORY;
			else if (parts[index].BufferType == SECBUFFER_EXTRA)
				left = parts[index].cbBuffer;
		drop_bytes(from, from->size - min(left, from->size));
	}
	return LDAP_SUCCESS;
}

/* ---- what a bind agreed on: the size of each piece in four bytes, its signature, and the piece ---- */

static ULONG protect_signed(connection *self, security *by, const BYTE *bytes, DWORD size)
{
	ULONG status = LDAP_SUCCESS;
	while (!status && size) {
		const DWORD now = min(size, by->most);
		BYTE *const piece = make_room((SIZE_T)4 + by->trailer + now);
		SecBuffer parts[2] = {{by->trailer, SECBUFFER_TOKEN, piece + 4}, {now, SECBUFFER_DATA, piece + 4 + by->trailer}};
		SecBufferDesc all = {SECBUFFER_VERSION, 2, parts};
		if (!piece)
			return LDAP_NO_MEMORY;
		memcpy(parts[1].pvBuffer, bytes, now);
		if ((by->seals ? EncryptMessage(&by->context, 0, &all, 0) : MakeSignature(&by->context, 0, &all, 0)) != SEC_E_OK) {
			status = LDAP_ENCODING_ERROR;
		} else {
			const DWORD whole = parts[0].cbBuffer + now;
			int index;
			for (index = 0; index < 4; ++index)
				piece[index] = (BYTE)(whole >> (24 - index * 8));
			/* A signature may be shorter than the room that it was said to need. */
			if (parts[0].cbBuffer < by->trailer)
				memmove(piece + 4 + parts[0].cbBuffer, parts[1].pvBuffer, now);
			status = self->tls.works ? protect_tls(self, piece, whole + 4) : send_all(self, piece, whole + 4);
		}
		give_back(piece);
		bytes += now;
		size -= now;
	}
	return status;
}

static ULONG unprotect_signed(security *by, pile *from, pile *to)
{
	while (from->size >= 4) {
		const DWORD whole = (DWORD)from->bytes[0] << 24 | from->bytes[1] << 16 | from->bytes[2] << 8 | from->bytes[3];
		SecBuffer parts[2] = {{by->trailer, SECBUFFER_TOKEN, from->bytes + 4}, {0, SECBUFFER_DATA, NULL}};
		SecBufferDesc all = {SECBUFFER_VERSION, 2, parts};
		if (whole > 0x1000000 || whole < by->trailer)
			return LDAP_DECODING_ERROR;
		if (from->size - 4 < whole)
			break;
		parts[1].cbBuffer = whole - by->trailer;
		parts[1].pvBuffer = from->bytes + 4 + by->trailer;
		if ((by->seals ? DecryptMessage(&by->context, &all, 0, NULL) : VerifySignature(&by->context, &all, 0, NULL)) != SEC_E_OK)
			return LDAP_DECODING_ERROR;
		if (!add_bytes(to, parts[1].pvBuffer, parts[1].cbBuffer))
			return LDAP_NO_MEMORY;
		drop_bytes(from, whole + 4);
	}
	return LDAP_SUCCESS;
}

ULONG protect(connection *self, security *by, const BYTE *bytes, DWORD size)
{
	return by == &self->tls ? protect_tls(self, bytes, size) : protect_signed(self, by, bytes, size);
}

ULONG unprotect(connection *self, security *by, pile *from, pile *to)
{
	return by == &self->tls ? unprotect_tls(self, by, from, to) : unprotect_signed(by, from, to);
}
