/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

/* Stores made from messages. The host keeps every store and opens those that come from elsewhere. */

__declspec(dllimport) HCERTSTORE WINAPI RavenOpenStore(LPCSTR provider, DWORD encoding, HCRYPTPROV_LEGACY cryptographic, DWORD flags, const void *parameter);

HCERTSTORE message_store(const struct message *message)
{
	const HCERTSTORE store = RavenOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
	DWORD at;

	for (at = 0; store && at < message->certificates.count; ++at)
		CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, message->certificates.at[at].data, message->certificates.at[at].size,
			CERT_STORE_ADD_ALWAYS, NULL);
	for (at = 0; store && at < message->revocations.count; ++at)
		CertAddEncodedCRLToStore(store, X509_ASN_ENCODING, message->revocations.at[at].data, message->revocations.at[at].size,
			CERT_STORE_ADD_ALWAYS, NULL);
	return store;
}

HCERTSTORE WINAPI CertOpenStore(LPCSTR provider, DWORD encoding, HCRYPTPROV_LEGACY cryptographic, DWORD flags, const void *parameter)
{
	if (provider != CERT_STORE_PROV_MSG)
		return RavenOpenStore(provider, encoding, cryptographic, flags, parameter);
	if (!parameter) {
		SetLastError((DWORD)E_INVALIDARG);
		return NULL;
	}
	return message_store(parameter);
}
