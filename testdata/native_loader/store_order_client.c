/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The order in which stores list what they hold, and certificates their properties. */
#include <windows.h>
#include <wincrypt.h>
#include "trust_lists_certificate.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "store_order_answers.inc"
#endif

#define BOTH (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
/* Where the number of the certificate and the issuer of the revocations are. */
enum { NUMBER_AT = 14, ISSUER_AT = 36 };

static const BYTE revocations[] = {
	0x30, 0x81, 0xa2, 0x30, 0x4e, 0x02, 0x01, 0x01, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01,
	0x0b, 0x05, 0x00, 0x30, 0x1c, 0x31, 0x1a, 0x30, 0x18, 0x06, 0x03, 0x55, 0x04, 0x03, 0x13, 0x11, 0x52, 0x61, 0x76, 0x65,
	0x6e, 0x20, 0x74, 0x72, 0x75, 0x73, 0x74, 0x20, 0x6c, 0x69, 0x73, 0x74, 0x73, 0x17, 0x0d, 0x32, 0x30, 0x30, 0x31, 0x30,
	0x31, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x5a, 0x17, 0x0d, 0x34, 0x39, 0x31, 0x32, 0x33, 0x31, 0x32, 0x33, 0x35, 0x39,
	0x35, 0x39, 0x5a, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b, 0x05, 0x00, 0x03, 0x41,
	0x00, 0x63, 0xbc, 0x97, 0x4e, 0x91, 0x26, 0x1f, 0x72, 0x4d, 0x84, 0x09, 0xa9, 0x57, 0x01, 0xef, 0x18, 0x36, 0x22, 0x32,
	0x5d, 0x0c, 0x1d, 0x79, 0x66, 0x56, 0xd3, 0x3b, 0x50, 0x91, 0x2a, 0x6b, 0x5a, 0x02, 0x1b, 0x7a, 0x57, 0x79, 0xc6, 0x82,
	0x28, 0xbf, 0xa4, 0x7d, 0xdc, 0xdd, 0x88, 0x4d, 0x46, 0x47, 0x80, 0x80, 0xa4, 0xb5, 0x11, 0x03, 0x87, 0xdb, 0x8f, 0xfe,
	0x7a, 0x12, 0x8e, 0x1c, 0x8a};

/* Certificates that differ by their number, and lists of revocations that differ by their issuer. */
static const BYTE *certificate(int which)
{
	static BYTE made[8][sizeof trust_lists_certificate];
	for (UINT at = 0; at < sizeof made[0]; ++at)
		made[which][at] = trust_lists_certificate[at];
	made[which][NUMBER_AT + 1] = (BYTE)which;
	return made[which];
}

static const BYTE *revocation(int which)
{
	static BYTE made[8][sizeof revocations];
	for (UINT at = 0; at < sizeof made[0]; ++at)
		made[which][at] = revocations[at];
	made[which][ISSUER_AT] = (BYTE)('0' + which);
	return made[which];
}

static HCERTSTORE new_store(void) { return CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL); }

static void add(HCERTSTORE store, int which, DWORD disposition)
{
	CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, certificate(which), sizeof trust_lists_certificate, disposition, NULL);
}

static void show(const char *what, HCERTSTORE store)
{
	PCCERT_CONTEXT held = NULL;
	PCCRL_CONTEXT list = NULL;
	note("%s:", what);
	while ((held = CertEnumCertificatesInStore(store, held)))
		note(" %d", held->pbCertEncoded[NUMBER_AT + 1]);
	note(" revocations");
	while ((list = CertEnumCRLsInStore(store, list)))
		note(" %c", list->pbCrlEncoded[ISSUER_AT]);
	held = NULL;
	note(" found");
	while ((held = CertFindCertificateInStore(store, BOTH, 0, CERT_FIND_SUBJECT_STR_A, "Raven", held)))
		note(" %d", held->pbCertEncoded[NUMBER_AT + 1]);
	note("\n");
}

static void show_properties(const char *what, PCCERT_CONTEXT held)
{
	DWORD property = 0;
	note("%s:", what);
	while ((property = CertEnumCertificateContextProperties(held, property)))
		note(" %lu", property);
	note("\n");
}

static void save(HCERTSTORE store, DWORD form, const char *what, LPCSTR provider)
{
	CRYPT_DATA_BLOB saved = {0, NULL};
	CertSaveStore(store, BOTH, form, CERT_STORE_SAVE_TO_MEMORY, &saved, 0);
	saved.pbData = LocalAlloc(LPTR, saved.cbData + 1);
	CertSaveStore(store, BOTH, form, CERT_STORE_SAVE_TO_MEMORY, &saved, 0);
	note("%s has", what);
	for (DWORD at = 0; at + 4 < saved.cbData; ++at)
		if (saved.pbData[at] == 0x02 && saved.pbData[at + 1] == 0x02 && saved.pbData[at + 2] == 0x12)
			note(" %d", saved.pbData[at + 3]);
	note("\n");
	const HCERTSTORE again = CertOpenStore(provider, BOTH, 0, 0, &saved);
	show(what, again);
	CertCloseStore(again, 0);
	LocalFree(saved.pbData);
}

static void set(PCCERT_CONTEXT held, DWORD property)
{
	const CRYPT_DATA_BLOB value = {4, (BYTE *)L"a"};
	CertSetCertificateContextProperty(held, property, 0, &value);
}

typedef BOOL (WINAPI *get_property)(const void *context, DWORD property, void *data, DWORD *size);

/* What the library works out about an element on its own. */
static void show_made(const char *what, const void *context, get_property get)
{
	static const DWORD properties[] = {3, 4, 14, 15, 20, 24, 25, 28, 29, 87, 89, 90, 91, 92, 107, 118, 123};
	for (int at = 0; at < (int)ARRAYSIZE(properties); ++at) {
		BYTE data[128];
		DWORD size = sizeof data;
		SetLastError(0xdeadbeef);
		const BOOL done = get(context, properties[at], data, &size);
		note("%s %lu: %d", what, properties[at], done);
		if (!done)
			note(" %lx", GetLastError());
		for (DWORD byte = 0; done && byte < size; ++byte)
			note("%s%02x", byte ? "" : " ", data[byte]);
		note("\n");
	}
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	HCERTSTORE store = new_store();
	for (int which = 1; which < 5; ++which)
		add(store, which, CERT_STORE_ADD_NEW);
	for (int which = 1; which < 4; ++which)
		CertAddEncodedCRLToStore(store, X509_ASN_ENCODING, revocation(which), sizeof revocations, CERT_STORE_ADD_NEW, NULL);
	show("added", store);
	add(store, 2, CERT_STORE_ADD_REPLACE_EXISTING);
	show("replaced", store);
	add(store, 3, CERT_STORE_ADD_REPLACE_EXISTING_INHERIT_PROPERTIES);
	show("replaced with properties", store);
	add(store, 1, CERT_STORE_ADD_USE_EXISTING);
	show("kept", store);
	add(store, 1, CERT_STORE_ADD_ALWAYS);
	show("twice", store);
	save(store, CERT_STORE_SAVE_AS_STORE, "serialized", CERT_STORE_PROV_SERIALIZED);
	save(store, CERT_STORE_SAVE_AS_PKCS7, "message", CERT_STORE_PROV_PKCS7);
	const HCERTSTORE second = new_store(), all = CertOpenStore(CERT_STORE_PROV_COLLECTION, 0, 0, 0, NULL);
	add(second, 6, CERT_STORE_ADD_NEW);
	add(second, 7, CERT_STORE_ADD_NEW);
	CertAddStoreToCollection(all, store, CERT_PHYSICAL_STORE_ADD_ENABLE_FLAG, 0);
	CertAddStoreToCollection(all, second, CERT_PHYSICAL_STORE_ADD_ENABLE_FLAG, 0);
	show("collection", all);
	add(all, 5, CERT_STORE_ADD_NEW);
	show("collection and one", all);
	show("the first", store);
	show("the second", second);
	const HCERTSTORE ranked = CertOpenStore(CERT_STORE_PROV_COLLECTION, 0, 0, 0, NULL);
	CertAddStoreToCollection(ranked, store, 0, 1);
	CertAddStoreToCollection(ranked, second, 0, 2);
	show("ranked", ranked);
	PCCERT_CONTEXT held = CertCreateCertificateContext(X509_ASN_ENCODING, certificate(1), sizeof trust_lists_certificate);
	show_properties("fresh", held);
	set(held, CERT_FRIENDLY_NAME_PROP_ID);
	set(held, 0x8001);
	set(held, CERT_DESCRIPTION_PROP_ID);
	show_properties("three", held);
	set(held, 0x8001);
	show_properties("the second again", held);
	BYTE hash[32];
	DWORD size = sizeof hash;
	CertGetCertificateContextProperty(held, CERT_SHA1_HASH_PROP_ID, hash, &size);
	show_properties("a hash", held);
	PCCERT_CONTEXT copy = NULL;
	CertAddCertificateContextToStore(second, held, CERT_STORE_ADD_ALWAYS, &copy);
	show_properties("a copy", copy);
	CertFreeCertificateContext(copy);
	CertFreeCertificateContext(held);
	held = CertCreateCertificateContext(X509_ASN_ENCODING, certificate(1), sizeof trust_lists_certificate);
	show_made("certificate", held, (get_property)CertGetCertificateContextProperty);
	show_properties("after that", held);
	CertFreeCertificateContext(held);
	const PCCRL_CONTEXT list = CertCreateCRLContext(X509_ASN_ENCODING, revocation(1), sizeof revocations);
	show_made("revocations", list, (get_property)CertGetCRLContextProperty);
	CertFreeCRLContext(list);
	CertCloseStore(ranked, 0);
	CertCloseStore(all, 0);
	CertCloseStore(second, 0);
	CertCloseStore(store, 0);
	measured_end();
}
