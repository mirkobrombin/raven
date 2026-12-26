/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What CryptQueryObject recognises: certificates and lists as they are, as stores write them, in messages and as text. */
#include <windows.h>
#include <wincrypt.h>
#include "trust_lists_certificate.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "object_queries_answers.inc"
#endif

#define BOTH (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)

/* A list of revocations and a trust list, both of nobody. */
static const BYTE revocations[] = {0x30, 0x4c, 0x30, 0x36, 0x02, 0x01, 0x01, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b, 0x05, 0x00, 0x30, 0x13, 0x31, 0x11, 0x30, 0x0f,
	0x06, 0x03, 0x55, 0x04, 0x03, 0x13, 0x08, 'R', 'e', 'v', 'o', 'k', 'e', 'r', 's', 0x17, 0x0d, '2', '0', '0', '1', '0', '1', '0', '0', '0', '0', '0', '0', 'Z', 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48,
	0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b, 0x05, 0x00, 0x03, 0x03, 0x00, 0x12, 0x34};
static const BYTE trust[] = {0x30, 0x43, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02, 0xa0, 0x36, 0x30, 0x34, 0x02, 0x01, 0x01, 0x31, 0x00, 0x30, 0x2b, 0x06, 0x09, 0x2b, 0x06, 0x01, 0x04,
	0x01, 0x82, 0x37, 0x0a, 0x01, 0xa0, 0x1e, 0x30, 0x1c, 0x30, 0x00, 0x17, 0x0d, '2', '0', '0', '1', '0', '1', '0', '0', '0', '0', '0', '0', 'Z', 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00,
	0x31, 0x00};

static void count(HCERTSTORE store)
{
	int certificates = 0, lists = 0, trusts = 0;
	const void *held = NULL;
	while ((held = CertEnumCertificatesInStore(store, held)))
		++certificates;
	while ((held = CertEnumCRLsInStore(store, held)))
		++lists;
	while ((held = CertEnumCTLsInStore(store, held)))
		++trusts;
	note(" holds %d %d", certificates, lists);
	note(" %d", trusts);
}

static void ask(const char *what, const BYTE *data, DWORD size, DWORD contents, DWORD formats)
{
	const CRYPT_DATA_BLOB blob = {size, (BYTE *)data};
	DWORD encoding = 0, content = 0, format = 0;
	HCERTSTORE store = NULL;
	HCRYPTMSG message = NULL;
	const void *context = NULL;
	SetLastError(0xdeadbeef);
	const BOOL done = CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &blob, contents, formats, 0, &encoding, &content, &format, &store, &message, &context);
	note("%s %lx: %d", what, contents, done);
	if (!done)
		note(" %lx", GetLastError());
	note(" encoding %lx content %lu format %lu store %d message %d context %d", encoding, content, format, store != NULL, message != NULL, context != NULL);
	if (store)
		count(store);
	note("\n");
	if (context && (content == CERT_QUERY_CONTENT_CERT || content == CERT_QUERY_CONTENT_SERIALIZED_CERT))
		CertFreeCertificateContext(context);
	else if (context && (content == CERT_QUERY_CONTENT_CRL || content == CERT_QUERY_CONTENT_SERIALIZED_CRL))
		CertFreeCRLContext(context);
	else if (context && (content == CERT_QUERY_CONTENT_CTL || content == CERT_QUERY_CONTENT_SERIALIZED_CTL))
		CertFreeCTLContext(context);
	if (message)
		CryptMsgClose(message);
	if (store)
		CertCloseStore(store, 0);
}

static void ask_all(const char *what, const BYTE *data, DWORD size)
{
	static char text[4096];
	char title[64];
	DWORD length = sizeof text;
	ask(what, data, size, CERT_QUERY_CONTENT_FLAG_ALL, CERT_QUERY_FORMAT_FLAG_ALL);
	ask(what, data, size, CERT_QUERY_CONTENT_FLAG_ALL & ~(CERT_QUERY_CONTENT_FLAG_CERT | CERT_QUERY_CONTENT_FLAG_CTL | CERT_QUERY_CONTENT_FLAG_CRL), CERT_QUERY_FORMAT_FLAG_ALL);
	ask(what, data, size, CERT_QUERY_CONTENT_FLAG_ALL, CERT_QUERY_FORMAT_FLAG_BASE64_ENCODED);
	CryptBinaryToStringA(data, size, CRYPT_STRING_BASE64, text, &length);
	wsprintfA(title, "%s as text", what);
	ask(title, (const BYTE *)text, length, CERT_QUERY_CONTENT_FLAG_ALL, CERT_QUERY_FORMAT_FLAG_ALL);
	length = sizeof text;
	CryptBinaryToStringA(data, size, CRYPT_STRING_BASE64HEADER, text, &length);
	wsprintfA(title, "%s under a heading", what);
	ask(title, (const BYTE *)text, length, CERT_QUERY_CONTENT_FLAG_ALL, CERT_QUERY_FORMAT_FLAG_ALL);
	ask(title, (const BYTE *)text, length, CERT_QUERY_CONTENT_FLAG_ALL, CERT_QUERY_FORMAT_FLAG_BINARY);
	ask(what, data, size - 1, CERT_QUERY_CONTENT_FLAG_ALL, CERT_QUERY_FORMAT_FLAG_ALL);
}

static void save(HCERTSTORE store, DWORD form, const char *what)
{
	CRYPT_DATA_BLOB saved = {0, NULL};
	CertSaveStore(store, BOTH, form, CERT_STORE_SAVE_TO_MEMORY, &saved, 0);
	saved.pbData = LocalAlloc(LPTR, saved.cbData + 1);
	CertSaveStore(store, BOTH, form, CERT_STORE_SAVE_TO_MEMORY, &saved, 0);
	ask_all(what, saved.pbData, saved.cbData);
	LocalFree(saved.pbData);
}

void raven_entry(void)
{
	static BYTE element[2048];
	DWORD size = sizeof element;
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	const PCCERT_CONTEXT certificate = CertCreateCertificateContext(X509_ASN_ENCODING, trust_lists_certificate, sizeof trust_lists_certificate);
	const PCCRL_CONTEXT list = CertCreateCRLContext(X509_ASN_ENCODING, revocations, sizeof revocations);
	const PCCTL_CONTEXT allowed = CertCreateCTLContext(BOTH, trust, sizeof trust);
	note("made %d %d", certificate != NULL, list != NULL);
	note(" %d\n", allowed != NULL);
	ask_all("certificate", trust_lists_certificate, sizeof trust_lists_certificate);
	ask_all("revocations", revocations, sizeof revocations);
	ask_all("trust list", trust, sizeof trust);
	CertSerializeCertificateStoreElement(certificate, 0, element, &size);
	ask_all("certificate element", element, size);
	size = sizeof element;
	CertSerializeCRLStoreElement(list, 0, element, &size);
	ask_all("revocations element", element, size);
	size = sizeof element;
	CertSerializeCTLStoreElement(allowed, 0, element, &size);
	ask_all("trust element", element, size);
	const HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
	CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_ALWAYS, NULL);
	CertAddCRLContextToStore(store, list, CERT_STORE_ADD_ALWAYS, NULL);
	save(store, CERT_STORE_SAVE_AS_PKCS7, "message");
	CertAddCTLContextToStore(store, allowed, CERT_STORE_ADD_ALWAYS, NULL);
	save(store, CERT_STORE_SAVE_AS_STORE, "store");
	save(store, CERT_STORE_SAVE_AS_PKCS7, "message without the trust list");
	ask_all("nothing known", (const BYTE *)"nothing known", 13);
	CertCloseStore(store, 0);
	CertFreeCertificateContext(certificate);
	CertFreeCRLContext(list);
	CertFreeCTLContext(allowed);
	measured_end();
}
