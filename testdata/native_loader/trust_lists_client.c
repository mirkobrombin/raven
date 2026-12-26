/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Certificate trust lists: reading and writing them, what a context tells, the stores that hold them and what is found in them. */
#include <windows.h>
#include <wincrypt.h>
#include "trust_lists_certificate.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "trust_lists_answers.inc"
#endif

#define BOTH (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
#define UNSET 0xdeadbeef

/* ---- the lists the calls are made with ---- */

typedef struct bytes {
	BYTE data[1 << 15];
	DWORD size;
} bytes;

static void put(bytes *to, const void *data, DWORD size)
{
	for (DWORD at = 0; at < size; ++at)
		to->data[to->size++] = ((const BYTE *)data)[at];
}

static void wrap(bytes *to, BYTE tag, const void *data, DWORD size)
{
	const BYTE head[4] = {tag, size > 255 ? 0x82 : size > 127 ? 0x81 : (BYTE)size, size > 255 ? (BYTE)(size >> 8) : (BYTE)size, (BYTE)size};
	put(to, head, size > 255 ? 4 : size > 127 ? 3 : 2);
	put(to, data, size);
}

static const BYTE usage_first[] = {0x06, 0x02, 0x2a, 0x03}, usage_second[] = {0x06, 0x03, 0x2a, 0x03, 0x04};
static const BYTE sha1_name[] = {0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00};
static const BYTE md5_name[] = {0x30, 0x0c, 0x06, 0x08, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x02, 0x05, 0x05, 0x00};
static const BYTE list_name[] = {0x06, 0x09, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x0a, 0x01};
static const BYTE signed_name[] = {0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02};
static const BYTE data_name[] = {0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x01};

typedef struct shape {
	int usages; /* 1: the first, 2: the second, 3: both */
	const char *name;
	int number;
	int year; /* of this update */
	BOOL ends, md5, extension;
	int entries; /* 0: none; otherwise the hash of the certificate is among them */
	BOOL longer; /* whether a subject has 32 bytes and not 20 */
} shape;

static BYTE certificate_hash[20];

static void entry_of(bytes *to, const BYTE *id, DWORD size, BOOL attribute)
{
	static const BYTE friendly[] = {0x30, 0x0a, 0x06, 0x03, 0x2a, 0x03, 0x05, 0x31, 0x03, 0x02, 0x01, 0x07};
	static bytes inside;
	inside.size = 0;
	wrap(&inside, 0x04, id, size);
	if (attribute)
		wrap(&inside, 0x31, friendly, sizeof friendly);
	wrap(to, 0x30, inside.data, inside.size);
}

/* The list itself, as a message holds it. */
static void inner_list(bytes *to, const shape *of)
{
	static bytes inside, part;
	inside.size = part.size = 0;
	char time[16];
	if (of->usages & 1)
		put(&part, usage_first, sizeof usage_first);
	if (of->usages & 2)
		put(&part, usage_second, sizeof usage_second);
	wrap(&inside, 0x30, part.data, part.size);
	if (of->name)
		wrap(&inside, 0x04, of->name, lstrlenA(of->name));
	if (of->number) {
		const BYTE number[2] = {(BYTE)(of->number >> 8), (BYTE)of->number};
		wrap(&inside, 0x02, number, 2);
	}
	wrap(&inside, 0x17, time, wsprintfA(time, "%02d0304050607Z", of->year));
	if (of->ends)
		wrap(&inside, 0x17, time, wsprintfA(time, "%02d0304050607Z", of->year + 1));
	if (of->md5)
		put(&inside, md5_name, sizeof md5_name);
	else
		put(&inside, sha1_name, sizeof sha1_name);
	if (of->entries) {
		part.size = 0;
		for (int at = 0; at < of->entries; ++at) {
			BYTE id[32];
			for (int byte = 0; byte < 32; ++byte)
				id[byte] = at == 1 && byte < 20 ? certificate_hash[byte] : at > 15 && byte < 2 ? (BYTE)(at >> byte * 8) : (BYTE)(at * 16 + byte);
			entry_of(&part, id, of->longer ? 32 : 20, at != 0);
		}
		wrap(&inside, 0x30, part.data, part.size);
	}
	if (of->extension) {
		static const BYTE extension[] = {0x30, 0x0c, 0x30, 0x0a, 0x06, 0x03, 0x2a, 0x03, 0x06, 0x04, 0x03, 0x02, 0x01, 0x09};
		wrap(&inside, 0xa0, extension, sizeof extension);
	}
	wrap(to, 0x30, inside.data, inside.size);
}

/* The message around it; nobody has signed it. */
static void message_of(bytes *to, const BYTE *content_name, DWORD name_size, const bytes *content)
{
	static bytes first, second, third;
	static const BYTE version[] = {0x02, 0x01, 0x01, 0x31, 0x00}, no_signers[] = {0x31, 0x00};
	first.size = second.size = third.size = 0;
	put(&first, content_name, name_size);
	wrap(&first, 0xa0, content->data, content->size);
	put(&second, version, sizeof version);
	wrap(&second, 0x30, first.data, first.size);
	put(&second, no_signers, sizeof no_signers);
	wrap(&third, 0x30, second.data, second.size);
	first.size = 0;
	put(&first, signed_name, sizeof signed_name);
	wrap(&first, 0xa0, third.data, third.size);
	to->size = 0;
	wrap(to, 0x30, first.data, first.size);
}

static void list_of(bytes *to, const shape *of)
{
	static bytes inside;
	inside.size = 0;
	inner_list(&inside, of);
	message_of(to, list_name, sizeof list_name, &inside);
}

static const shape plain = {1, NULL, 0, 20, FALSE, FALSE, FALSE, 3, FALSE}, later = {1, NULL, 0, 22, FALSE, FALSE, FALSE, 2, FALSE},
	named = {3, "raven", 0x1234, 21, TRUE, FALSE, TRUE, 4, FALSE}, other_name = {1, "other", 0, 20, FALSE, TRUE, FALSE, 1, FALSE}, bare = {0, NULL, 0, 20, FALSE, FALSE, FALSE, 0, FALSE},
	second_use = {2, NULL, 0, 20, FALSE, FALSE, FALSE, 1, FALSE};
static bytes list_plain, list_later, list_named, list_other, list_bare, list_second;

/* ---- what is told ---- */

static void show_blob(const char *name, const BYTE *data, DWORD size)
{
	note(" %s %lu", name, size);
	if (size)
		note(":");
	for (DWORD at = 0; at < size && at < 64; ++at)
		note("%02x", data[at]);
}

static void show_algorithm(const CRYPT_ALGORITHM_IDENTIFIER *algorithm)
{
	note(" algorithm %s", algorithm->pszObjId ? algorithm->pszObjId : "none");
	show_blob("with", algorithm->Parameters.pbData, algorithm->Parameters.cbData);
}

static void show_info(const CTL_INFO *info)
{
	note(" version %lu usages %lu", info->dwVersion, info->SubjectUsage.cUsageIdentifier);
	for (DWORD at = 0; at < info->SubjectUsage.cUsageIdentifier; ++at)
		note(" %s", info->SubjectUsage.rgpszUsageIdentifier[at]);
	show_blob("name", info->ListIdentifier.pbData, info->ListIdentifier.cbData);
	show_blob("number", info->SequenceNumber.pbData, info->SequenceNumber.cbData);
	note(" from %lx %lx to %lx %lx", info->ThisUpdate.dwHighDateTime, info->ThisUpdate.dwLowDateTime, info->NextUpdate.dwHighDateTime, info->NextUpdate.dwLowDateTime);
	show_algorithm(&info->SubjectAlgorithm);
	note(" entries %lu\n", info->cCTLEntry);
	for (DWORD at = 0; info->rgCTLEntry && at < info->cCTLEntry; ++at) {
		const CTL_ENTRY *const entry = &info->rgCTLEntry[at];
		note("  entry %lu", at);
		show_blob("subject", entry->SubjectIdentifier.pbData, entry->SubjectIdentifier.cbData);
		note(" attributes %lu", entry->cAttribute);
		for (DWORD each = 0; each < entry->cAttribute; ++each) {
			note(" %s %lu", entry->rgAttribute[each].pszObjId, entry->rgAttribute[each].cValue);
			for (DWORD value = 0; value < entry->rgAttribute[each].cValue; ++value)
				show_blob("value", entry->rgAttribute[each].rgValue[value].pbData, entry->rgAttribute[each].rgValue[value].cbData);
		}
		note("\n");
	}
	note("  extensions %lu", info->cExtension);
	for (DWORD at = 0; at < info->cExtension; ++at) {
		note(" %s %d", info->rgExtension[at].pszObjId, info->rgExtension[at].fCritical);
		show_blob("value", info->rgExtension[at].Value.pbData, info->rgExtension[at].Value.cbData);
	}
	note("\n");
}

static void show_context(const char *what, PCCTL_CONTEXT list)
{
	note("%s: %d", what, list != NULL);
	if (!list) {
		note(" %lx\n", GetLastError());
		return;
	}
	note(" encoding %lx encoded %lu content %lu store %d message %d", list->dwMsgAndCertEncodingType, list->cbCtlEncoded, list->cbCtlContent,
		list->hCertStore != NULL, list->hCryptMsg != NULL);
	show_blob("begins", list->pbCtlContent, list->cbCtlContent < 8 ? list->cbCtlContent : 8);
	show_info(list->pCtlInfo);
}

/* Which of the lists a context is, by its bytes. */
static const char *which(PCCTL_CONTEXT list)
{
	static const struct {
		const bytes *list;
		const char *name;
	} known[] = {{&list_plain, "plain"}, {&list_later, "later"}, {&list_named, "named"}, {&list_other, "other"}, {&list_bare, "bare"}, {&list_second, "second"}};
	if (!list)
		return "none";
	for (int at = 0; at < 6; ++at)
		if (list->cbCtlEncoded == known[at].list->size) {
			DWORD same = 0;
			while (same < list->cbCtlEncoded && list->pbCtlEncoded[same] == known[at].list->data[same])
				++same;
			if (same == list->cbCtlEncoded)
				return known[at].name;
		}
	return "unknown";
}

static void show_store(const char *what, HCERTSTORE store)
{
	PCCTL_CONTEXT list = NULL;
	note("%s holds", what);
	SetLastError(UNSET);
	while ((list = CertEnumCTLsInStore(store, list)))
		note(" %s", which(list));
	note(" end %lx\n", GetLastError());
}

static HCERTSTORE new_store(void) { return CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL); }

/* ---- the measures ---- */

static void create(const char *what, DWORD encoding, const BYTE *data, DWORD size)
{
	SetLastError(UNSET);
	const PCCTL_CONTEXT list = CertCreateCTLContext(encoding, data, size);
	show_context(what, list);
	SetLastError(UNSET);
	note("free %d", CertFreeCTLContext(list));
	note(" %lx\n", GetLastError());
}

static void contexts(void)
{
	static bytes made, inside;
	create("nothing", 0, NULL, 0);
	create("nothing read", X509_ASN_ENCODING, NULL, 0);
	create("no encoding", 0, list_plain.data, list_plain.size);
	create("certificates only", X509_ASN_ENCODING, list_plain.data, list_plain.size);
	create("messages only", PKCS_7_ASN_ENCODING, list_plain.data, list_plain.size);
	create("both", BOTH, list_plain.data, list_plain.size);
	create("named", BOTH, list_named.data, list_named.size);
	create("bare", BOTH, list_bare.data, list_bare.size);
	create("other", BOTH, list_other.data, list_other.size);
	create("cut", BOTH, list_plain.data, list_plain.size - 5);
	made = list_plain;
	put(&made, "zz", 2);
	create("followed", BOTH, made.data, made.size);
	inside.size = 0;
	inner_list(&inside, &plain);
	create("without a message", BOTH, inside.data, inside.size);
	message_of(&made, data_name, sizeof data_name, &inside);
	create("as data", BOTH, made.data, made.size);
	create("a certificate", BOTH, trust_lists_certificate, sizeof trust_lists_certificate);
	inside.size -= 3;
	message_of(&made, list_name, sizeof list_name, &inside);
	create("cut inside", BOTH, made.data, made.size);
	const PCCTL_CONTEXT list = CertCreateCTLContext(BOTH, list_plain.data, list_plain.size), again = CertDuplicateCTLContext(list);
	note("duplicate %d", again == list);
	note(" %d", CertFreeCTLContext(again));
	note(" %s", which(list));
	note(" %d", CertFreeCTLContext(list));
	SetLastError(UNSET);
	note(" none %d", CertDuplicateCTLContext(NULL) == NULL);
	note(" %d", CertFreeCTLContext(NULL));
	note(" %lx\n", GetLastError());
}

static void created_context(const char *what, DWORD type, DWORD encoding, DWORD flags)
{
	SetLastError(UNSET);
	const PCCTL_CONTEXT list = CertCreateContext(type, encoding, list_named.data, list_named.size, flags, NULL);
	show_context(what, list);
	if (list)
		CertFreeCTLContext(list);
}

static void show_properties(PCCTL_CONTEXT list)
{
	DWORD property = 0;
	note("properties");
	SetLastError(UNSET);
	while ((property = CertEnumCTLContextProperties(list, property)))
		note(" %lu", property);
	note(" end %lx\n", GetLastError());
}

static void get_property(PCCTL_CONTEXT list, DWORD property)
{
	BYTE data[64] = {0};
	DWORD size = UNSET;
	SetLastError(UNSET);
	note("property %lu:", property);
	note(" %d", CertGetCTLContextProperty(list, property, NULL, &size));
	note(" %lx", size);
	note(" %lx", GetLastError());
	size = 3;
	SetLastError(UNSET);
	note(" small %d", CertGetCTLContextProperty(list, property, data, &size));
	note(" %lx", size);
	note(" %lx", GetLastError());
	size = sizeof data;
	SetLastError(UNSET);
	const BOOL done = CertGetCTLContextProperty(list, property, data, &size);
	note(" whole %d", done);
	note(" %lx", GetLastError());
	if (done)
		show_blob("is", data, size);
	note("\n");
}

static void properties(void)
{
	static const WCHAR text[] = L"friendly";
	const PCCTL_CONTEXT list = CertCreateCTLContext(BOTH, list_named.data, list_named.size);
	const CRYPT_DATA_BLOB name = {sizeof text, (BYTE *)text};
	show_properties(list);
	get_property(list, CERT_ACCESS_STATE_PROP_ID);
	get_property(list, CERT_FRIENDLY_NAME_PROP_ID);
	show_properties(list);
	get_property(list, CERT_SHA1_HASH_PROP_ID);
	show_properties(list);
	get_property(list, CERT_MD5_HASH_PROP_ID);
	get_property(list, CERT_SIGNATURE_HASH_PROP_ID);
	get_property(list, CERT_SHA256_HASH_PROP_ID);
	get_property(list, 0);
	SetLastError(UNSET);
	note("set %d", CertSetCTLContextProperty(list, CERT_FRIENDLY_NAME_PROP_ID, 0, &name));
	note(" %lx\n", GetLastError());
	get_property(list, CERT_FRIENDLY_NAME_PROP_ID);
	show_properties(list);
	SetLastError(UNSET);
	note("take %d", CertSetCTLContextProperty(list, CERT_FRIENDLY_NAME_PROP_ID, 0, NULL));
	note(" %lx\n", GetLastError());
	show_properties(list);
	CertFreeCTLContext(list);
}

static void show_entry(const char *what, PCCTL_CONTEXT list, PCTL_ENTRY entry)
{
	note(" %s ", what);
	if (!entry)
		note("none %lx", GetLastError());
	else if (list->pCtlInfo->rgCTLEntry && entry >= list->pCtlInfo->rgCTLEntry && entry < list->pCtlInfo->rgCTLEntry + list->pCtlInfo->cCTLEntry)
		note("%d", (int)(entry - list->pCtlInfo->rgCTLEntry));
	else
		note("elsewhere");
}

static void find_subjects(const char *what, const bytes *from, PCCERT_CONTEXT certificate)
{
	const PCCTL_CONTEXT list = CertCreateCTLContext(BOTH, from->data, from->size);
	BYTE id[20];
	for (int at = 0; at < 20; ++at)
		id[at] = (BYTE)(2 * 16 + at);
	CTL_ANY_SUBJECT_INFO any = {{NULL, {0, NULL}}, {20, id}};
	note("subjects of %s:", what);
	SetLastError(UNSET);
	show_entry("any", list, CertFindSubjectInCTL(BOTH, CTL_ANY_SUBJECT_TYPE, &any, list, 0));
	SetLastError(UNSET);
	any.SubjectAlgorithm.pszObjId = szOID_OIWSEC_sha1;
	show_entry("sha1", list, CertFindSubjectInCTL(BOTH, CTL_ANY_SUBJECT_TYPE, &any, list, 0));
	SetLastError(UNSET);
	any.SubjectAlgorithm.pszObjId = szOID_RSA_MD5;
	show_entry("md5", list, CertFindSubjectInCTL(BOTH, CTL_ANY_SUBJECT_TYPE, &any, list, 0));
	SetLastError(UNSET);
	any.SubjectAlgorithm.pszObjId = NULL;
	any.SubjectIdentifier.cbData = 19;
	show_entry("shorter", list, CertFindSubjectInCTL(BOTH, CTL_ANY_SUBJECT_TYPE, &any, list, 0));
	SetLastError(UNSET);
	show_entry("certificate", list, CertFindSubjectInCTL(BOTH, CTL_CERT_SUBJECT_TYPE, (void *)certificate, list, 0));
	SetLastError(UNSET);
	show_entry("no encoding", list, CertFindSubjectInCTL(0, CTL_CERT_SUBJECT_TYPE, (void *)certificate, list, 0));
	SetLastError(UNSET);
	show_entry("flags", list, CertFindSubjectInCTL(BOTH, CTL_CERT_SUBJECT_TYPE, (void *)certificate, list, 1));
	SetLastError(UNSET);
	show_entry("type 3", list, CertFindSubjectInCTL(BOTH, 3, (void *)certificate, list, 0));
	note("\n");
	CRYPT_DATA_BLOB wanted = {20, id}, found = {UNSET, NULL};
	SetLastError(UNSET);
	note("sorted %d", CertFindSubjectInSortedCTL(&wanted, list, 0, NULL, &found));
	note(" %lx\n", GetLastError());
	void *next = NULL;
	SetLastError(UNSET);
	note("walk");
	for (int at = 0; at < 5 && CertEnumSubjectInSortedCTL(list, &next, &wanted, &found); ++at) {
		show_blob("subject", wanted.pbData, wanted.cbData);
		show_blob("attributes", found.pbData, found.cbData);
	}
	note(" end %lx", GetLastError());
	note(" %d", next != NULL);
	note("\n");
	CertFreeCTLContext(list);
}

static void add(HCERTSTORE store, const char *what, const bytes *list, DWORD disposition)
{
	PCCTL_CONTEXT made = NULL;
	SetLastError(UNSET);
	note("add %s", what);
	note(" %lu", disposition);
	note(": %d", CertAddEncodedCTLToStore(store, BOTH, list->data, list->size, disposition, &made));
	note(" %lx", GetLastError());
	note(" %s", which(made));
	if (made)
		note(" store %d", made->hCertStore == store);
	note("\n");
	if (made)
		CertFreeCTLContext(made);
}

static void placing(void)
{
	HCERTSTORE store = new_store();
	SetLastError(UNSET);
	note("add nothing %d", CertAddEncodedCTLToStore(store, BOTH, NULL, 0, CERT_STORE_ADD_ALWAYS, NULL));
	note(" %lx", GetLastError());
	SetLastError(UNSET);
	note(" no encoding %d", CertAddEncodedCTLToStore(store, 0, list_plain.data, list_plain.size, CERT_STORE_ADD_ALWAYS, NULL));
	note(" %lx", GetLastError());
	SetLastError(UNSET);
	note(" no store %d", CertAddEncodedCTLToStore(NULL, BOTH, list_plain.data, list_plain.size, CERT_STORE_ADD_ALWAYS, NULL));
	note(" %lx\n", GetLastError());
	show_store("empty", store);
	add(store, "plain", &list_plain, CERT_STORE_ADD_NEW);
	add(store, "plain", &list_plain, CERT_STORE_ADD_NEW);
	add(store, "later", &list_later, CERT_STORE_ADD_NEW);
	add(store, "later", &list_later, CERT_STORE_ADD_USE_EXISTING);
	show_store("store", store);
	add(store, "later", &list_later, CERT_STORE_ADD_NEWER);
	show_store("store", store);
	add(store, "plain", &list_plain, CERT_STORE_ADD_NEWER);
	add(store, "plain", &list_plain, CERT_STORE_ADD_REPLACE_EXISTING);
	add(store, "later", &list_later, CERT_STORE_ADD_ALWAYS);
	add(store, "named", &list_named, CERT_STORE_ADD_NEW);
	add(store, "other", &list_other, CERT_STORE_ADD_NEW);
	add(store, "second", &list_second, CERT_STORE_ADD_NEW);
	add(store, "bare", &list_bare, CERT_STORE_ADD_NEW);
	add(store, "plain", &list_plain, 8);
	add(store, "plain", &list_plain, 0);
	show_store("store", store);
	PCCTL_CONTEXT list = CertEnumCTLsInStore(store, NULL);
	SetLastError(UNSET);
	note("delete %d", CertDeleteCTLFromStore(list));
	note(" %lx none", GetLastError());
	SetLastError(UNSET);
	note(" %d", CertDeleteCTLFromStore(NULL));
	note(" %lx\n", GetLastError());
	show_store("store", store);
	const HCERTSTORE second = new_store();
	list = CertCreateCTLContext(BOTH, list_named.data, list_named.size);
	PCCTL_CONTEXT made = NULL;
	SetLastError(UNSET);
	note("add context %d", CertAddCTLContextToStore(second, list, CERT_STORE_ADD_ALWAYS, &made));
	note(" %s", which(made));
	note(" same %d", made == list);
	if (made)
		CertFreeCTLContext(made);
	made = NULL;
	SetLastError(UNSET);
	note(" link %d", CertAddCTLLinkToStore(second, list, CERT_STORE_ADD_ALWAYS, &made));
	note(" %lx", GetLastError());
	note(" %s", which(made));
	note("\n");
	if (made)
		CertFreeCTLContext(made);
	show_store("second", second);
	CertFreeCTLContext(list);
	CertCloseStore(second, 0);
	SetLastError(UNSET);
	note("close %d", CertCloseStore(store, CERT_CLOSE_STORE_CHECK_FLAG));
	note(" %lx\n", GetLastError());
}

static void find(HCERTSTORE store, const char *what, DWORD flags, DWORD type, const void *parameter)
{
	PCCTL_CONTEXT list = NULL;
	note("find %s:", what);
	SetLastError(UNSET);
	for (int at = 0; at < 8 && (list = CertFindCTLInStore(store, BOTH, flags, type, parameter, list)); ++at)
		note(" %s", which(list));
	note(" end %lx\n", GetLastError());
}

static void searches(PCCERT_CONTEXT certificate)
{
	const HCERTSTORE store = new_store();
	const bytes *const all[] = {&list_plain, &list_named, &list_other, &list_bare, &list_second};
	for (int at = 0; at < 5; ++at)
		CertAddEncodedCTLToStore(store, BOTH, all[at]->data, all[at]->size, CERT_STORE_ADD_ALWAYS, NULL);
	find(store, "any", 0, CTL_FIND_ANY, NULL);
	const PCCTL_CONTEXT list = CertCreateCTLContext(BOTH, list_named.data, list_named.size);
	BYTE hash[20];
	CRYPT_HASH_BLOB blob = {20, hash};
	DWORD size = 20;
	CertGetCTLContextProperty(list, CERT_SHA1_HASH_PROP_ID, hash, &size);
	find(store, "sha1", 0, CTL_FIND_SHA1_HASH, &blob);
	size = 16;
	CertGetCTLContextProperty(list, CERT_MD5_HASH_PROP_ID, hash, &size);
	blob.cbData = 16;
	find(store, "md5", 0, CTL_FIND_MD5_HASH, &blob);
	find(store, "existing", 0, CTL_FIND_EXISTING, list);
	char first[] = "1.2.3", second[] = "1.2.3.4";
	char *ids[] = {first, second};
	CTL_FIND_USAGE_PARA use = {sizeof use, {1, ids}, {0, NULL}, NULL};
	find(store, "usage", 0, CTL_FIND_USAGE, &use);
	find(store, "same usage", CTL_FIND_SAME_USAGE_FLAG, CTL_FIND_USAGE, &use);
	use.SubjectUsage.cUsageIdentifier = 2;
	find(store, "both usages", 0, CTL_FIND_USAGE, &use);
	use.SubjectUsage.cUsageIdentifier = 0;
	find(store, "no usage", 0, CTL_FIND_USAGE, &use);
	find(store, "exactly none", CTL_FIND_SAME_USAGE_FLAG, CTL_FIND_USAGE, &use);
	use.ListIdentifier.cbData = 5;
	use.ListIdentifier.pbData = (BYTE *)"raven";
	find(store, "a name", 0, CTL_FIND_USAGE, &use);
	use.ListIdentifier.cbData = CTL_FIND_NO_LIST_ID_CBDATA;
	find(store, "no name", 0, CTL_FIND_USAGE, &use);
	use.ListIdentifier.cbData = 0;
	use.pSigner = CTL_FIND_NO_SIGNER_PTR;
	find(store, "no signer", 0, CTL_FIND_USAGE, &use);
	use.pSigner = certificate->pCertInfo;
	find(store, "a signer", 0, CTL_FIND_USAGE, &use);
	use.pSigner = NULL;
	use.cbSize = 4;
	find(store, "small", 0, CTL_FIND_USAGE, &use);
	use.cbSize = sizeof use;
	CTL_FIND_SUBJECT_PARA subject = {sizeof subject, NULL, CTL_CERT_SUBJECT_TYPE, (void *)certificate};
	find(store, "a subject", 0, CTL_FIND_SUBJECT, &subject);
	use.SubjectUsage.cUsageIdentifier = 2;
	subject.pUsagePara = &use;
	find(store, "a subject and usage", 0, CTL_FIND_SUBJECT, &subject);
	find(store, "type 9", 0, 9, NULL);
	CertFreeCTLContext(list);
	CertCloseStore(store, 0);
}

static void serialized(void)
{
	static BYTE data[2048];
	static const WCHAR text[] = L"friendly";
	const CRYPT_DATA_BLOB name = {sizeof text, (BYTE *)text};
	const PCCTL_CONTEXT list = CertCreateCTLContext(BOTH, list_plain.data, list_plain.size);
	CertSetCTLContextProperty(list, CERT_FRIENDLY_NAME_PROP_ID, 0, &name);
	DWORD size = UNSET, type = UNSET;
	SetLastError(UNSET);
	note("written size %d", CertSerializeCTLStoreElement(list, 0, NULL, &size));
	note(" %lx", size);
	note(" %lx", GetLastError());
	size = 5;
	SetLastError(UNSET);
	note(" small %d", CertSerializeCTLStoreElement(list, 0, data, &size));
	note(" %lx", size);
	note(" %lx", GetLastError());
	size = sizeof data;
	SetLastError(UNSET);
	note(" whole %d", CertSerializeCTLStoreElement(list, 0, data, &size));
	note(" %lx", GetLastError());
	show_blob("is", data, size);
	note("\n");
	const HCERTSTORE store = new_store();
	const void *made = NULL;
	SetLastError(UNSET);
	note("read %d", CertAddSerializedElementToStore(store, data, size, CERT_STORE_ADD_ALWAYS, 0, CERT_STORE_ALL_CONTEXT_FLAG, &type, &made));
	note(" %lx", GetLastError());
	note(" type %lx", type);
	note(" %s", which(made));
	note("\n");
	if (made) {
		get_property(made, CERT_FRIENDLY_NAME_PROP_ID);
		CertFreeCTLContext(made);
	}
	SetLastError(UNSET);
	note("certificates only %d", CertAddSerializedElementToStore(store, data, size, CERT_STORE_ADD_ALWAYS, 0, CERT_STORE_CERTIFICATE_CONTEXT_FLAG, NULL, NULL));
	note(" %lx\n", GetLastError());
	CRYPT_DATA_BLOB saved = {0, NULL};
	note("save %d", CertSaveStore(store, BOTH, CERT_STORE_SAVE_AS_STORE, CERT_STORE_SAVE_TO_MEMORY, &saved, 0));
	saved.pbData = LocalAlloc(LPTR, saved.cbData + 1);
	note(" %d", CertSaveStore(store, BOTH, CERT_STORE_SAVE_AS_STORE, CERT_STORE_SAVE_TO_MEMORY, &saved, 0));
	note(" %lu\n", saved.cbData);
	const HCERTSTORE again = CertOpenStore(CERT_STORE_PROV_SERIALIZED, 0, 0, 0, &saved);
	show_store("read again", again);
	CertCloseStore(again, 0);
	LocalFree(saved.pbData);
	CertCloseStore(store, 0);
	CertFreeCTLContext(list);
}

static void walk(PCCTL_CONTEXT list)
{
	CRYPT_DATA_BLOB subject = {0, NULL}, attributes = {0, NULL};
	void *next = NULL;
	note("walk");
	SetLastError(UNSET);
	for (int at = 0; at < 20 && CertEnumSubjectInSortedCTL(list, &next, &subject, &attributes); ++at) {
		show_blob("subject", subject.pbData, subject.cbData);
		show_blob("attributes", attributes.pbData, attributes.cbData);
		note(" inside %d", subject.pbData >= list->pbCtlContent && subject.pbData < list->pbCtlContent + list->cbCtlContent);
	}
	note(" end %lx\n", GetLastError());
}

static void look_up(PCCTL_CONTEXT list, int first)
{
	BYTE id[20];
	CRYPT_DATA_BLOB wanted = {20, id}, found = {77, NULL};
	for (int at = 0; at < 20; ++at)
		id[at] = (BYTE)(first + at);
	SetLastError(UNSET);
	note("look up %d", first);
	note(": %d", CertFindSubjectInSortedCTL(&wanted, list, 0, NULL, &found));
	note(" %lx", GetLastError());
	show_blob("attributes", found.pbData, found.pbData ? found.cbData : 0);
	note("\n");
}

/* Lists laid out for a quick search: an extension says where the entries of each bucket begin. */
static void sorted_lists(void)
{
	static BYTE data[1 << 16];
	static bytes from;
	static const int counts[] = {1, 2, 4, 7, 12, 20, 45, 61, 62, 100, 200, 500, 5};
	CMSG_SIGNED_ENCODE_INFO sign = {sizeof sign};
	for (int each = 0; each < (int)ARRAYSIZE(counts); ++each)
		for (DWORD flags = 1; flags < 4; flags += 2) {
			shape of = plain;
			of.entries = counts[each];
			of.longer = counts[each] == 5;
			list_of(&from, &of);
			const PCCTL_CONTEXT list = CertCreateCTLContext(BOTH, from.data, from.size);
			DWORD size = sizeof data;
			SetLastError(UNSET);
			const BOOL made = CryptMsgEncodeAndSignCTL(BOTH, list->pCtlInfo, &sign, flags, data, &size);
			note("sorted %d", counts[each]);
			note(" with %lu", flags);
			note(": %d", made);
			note(" %lx", GetLastError());
			note("\n");
			CertFreeCTLContext(list);
			if (!made)
				continue;
			const PCCTL_CONTEXT sorted = CertCreateContext(CERT_STORE_CTL_CONTEXT, BOTH, data, size, CERT_CREATE_CONTEXT_SORTED_FLAG, NULL);
			const PCCTL_CONTEXT whole = CertCreateCTLContext(BOTH, data, size);
			if (whole) {
				const CTL_INFO *const info = whole->pCtlInfo;
				note(" extension %s of %lu:", info->rgExtension[0].pszObjId, info->rgExtension[0].Value.cbData);
				for (DWORD at = 0; at + 4 <= info->rgExtension[0].Value.cbData && at < 1200; at += 4)
					note(" %lx", *(const DWORD *)(info->rgExtension[0].Value.pbData + at));
				note("\n entries");
				for (DWORD at = 0; at < info->cCTLEntry && at < 20; ++at)
					show_blob("subject", info->rgCTLEntry[at].SubjectIdentifier.pbData, info->rgCTLEntry[at].SubjectIdentifier.cbData);
				note("\n");
				look_up(whole, 32);
				CertFreeCTLContext(whole);
			}
			if (sorted) {
				look_up(sorted, 0);
				look_up(sorted, 32);
				look_up(sorted, 200);
				walk(sorted);
				CertFreeCTLContext(sorted);
			}
			if (each < 1) {
				note(" bytes %lu ", size);
				for (DWORD at = 0; at < size && at < 600; ++at)
					note("%02x", data[at]);
				note("\n");
			}
		}
	const PCCTL_CONTEXT list = CertCreateContext(CERT_STORE_CTL_CONTEXT, BOTH, list_plain.data, list_plain.size, CERT_CREATE_CONTEXT_SORTED_FLAG, NULL);
	note("of a plain one\n");
	look_up(list, 0);
	look_up(list, 32);
	look_up(list, 33);
	walk(list);
	CertFreeCTLContext(list);
}

static void coding(void)
{
	static BYTE data[4096];
	static bytes inside;
	const PCCTL_CONTEXT list = CertCreateCTLContext(BOTH, list_named.data, list_named.size);
	inside.size = 0;
	inner_list(&inside, &named);
	DWORD size = sizeof data;
	SetLastError(UNSET);
	const BOOL written = CryptEncodeObject(BOTH, PKCS_CTL, list->pCtlInfo, data, &size);
	note("encode %d", written);
	note(" %lx", GetLastError());
	if (written)
		show_blob("is", data, size);
	DWORD same = 0;
	while (written && same < size && same < inside.size && data[same] == inside.data[same])
		++same;
	note(" as given %d\n", written && same == inside.size && size == inside.size);
	size = sizeof data;
	SetLastError(UNSET);
	const BOOL sorted = CryptEncodeObject(BOTH, PKCS_SORTED_CTL, list->pCtlInfo, data, &size);
	note("sorted %d", sorted);
	note(" %lx", GetLastError());
	if (sorted) {
		note(" %lu ", size);
		for (DWORD at = 0; at < size && at < 400; ++at)
			note("%02x", data[at]);
	}
	note("\n");
	size = sizeof data;
	SetLastError(UNSET);
	const BOOL read = CryptDecodeObject(BOTH, PKCS_CTL, inside.data, inside.size, 0, data, &size);
	note("decode %d", read);
	note(" %lx", GetLastError());
	if (read)
		show_info((CTL_INFO *)data);
	size = sizeof data;
	SetLastError(UNSET);
	note("by name %d", CryptDecodeObject(BOTH, szOID_CTL, inside.data, inside.size, 0, data, &size));
	note(" %lx\n", GetLastError());
	CMSG_SIGNED_ENCODE_INFO sign = {sizeof sign};
	for (DWORD flags = 0; flags < 2; ++flags) {
		size = sizeof data;
		SetLastError(UNSET);
		const BOOL made = CryptMsgEncodeAndSignCTL(BOTH, list->pCtlInfo, &sign, flags, data, &size);
		note("message %lu", flags);
		note(": %d", made);
		note(" %lx", GetLastError());
		if (made) {
			note(" %lu ", size);
			for (DWORD at = 0; at < size && at < 120; ++at)
				note("%02x", data[at]);
		}
		note("\n");
		if (made)
			create("made", BOTH, data, size);
	}
	size = sizeof data;
	SetLastError(UNSET);
	const BOOL made = CryptMsgSignCTL(BOTH, inside.data, inside.size, &sign, 0, data, &size);
	note("sign %d", made);
	note(" %lx", GetLastError());
	if (made)
		show_blob("is", data, size);
	note("\n");
	CertFreeCTLContext(list);
}

static void queries(void)
{
	static bytes inside;
	const CRYPT_DATA_BLOB blobs[] = {{list_plain.size, list_plain.data}, {inside.size, inside.data}};
	for (int at = 0; at < 1; ++at) {
		DWORD encoding = 0, content = 0, format = 0;
		HCERTSTORE store = NULL;
		HCRYPTMSG message = NULL;
		const void *context = NULL;
		SetLastError(UNSET);
		note("query %d", CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &blobs[at], CERT_QUERY_CONTENT_FLAG_ALL, CERT_QUERY_FORMAT_FLAG_ALL, 0, &encoding, &content, &format,
			&store, &message, &context));
		note(" %lx", GetLastError());
		note(" encoding %lx", encoding);
		note(" content %lu", content);
		note(" format %lu", format);
		note(" store %d", store != NULL);
		note(" message %d", message != NULL);
		note(" %s", which(context));
		note("\n");
		if (store)
			show_store("queried", store);
		if (context)
			CertFreeCTLContext(context);
		if (message)
			CryptMsgClose(message);
		if (store)
			CertCloseStore(store, 0);
	}
}

static void entries(PCCERT_CONTEXT certificate)
{
	static BYTE data[2048];
	static const WCHAR text[] = L"friendly";
	const CRYPT_DATA_BLOB name = {sizeof text, (BYTE *)text};
	PCTL_ENTRY const entry = (PCTL_ENTRY)data;
	DWORD size = 0;
	for (int step = 0; step < 3; ++step) {
		SetLastError(UNSET);
		note("entry size %d", CertCreateCTLEntryFromCertificateContextProperties(certificate, 0, NULL, step == 2 ? CTL_ENTRY_FROM_PROP_CHAIN_FLAG : 0, NULL, NULL, &size));
		note(" %d", size > 0);
		note(" %lx", GetLastError());
		size = sizeof data;
		SetLastError(UNSET);
		const BOOL made = CertCreateCTLEntryFromCertificateContextProperties(certificate, 0, NULL, step == 2 ? CTL_ENTRY_FROM_PROP_CHAIN_FLAG : 0, NULL, entry, &size);
		note(" made %d", made);
		note(" %lx", GetLastError());
		if (made) {
			show_blob("subject", entry->SubjectIdentifier.pbData, entry->SubjectIdentifier.cbData);
			note(" attributes %lu", entry->cAttribute);
			for (DWORD each = 0; each < entry->cAttribute; ++each) {
				note(" %s %lu", entry->rgAttribute[each].pszObjId, entry->rgAttribute[each].cValue);
				if (step < 2 && entry->rgAttribute[each].cValue)
					show_blob("value", entry->rgAttribute[each].rgValue[0].pbData, entry->rgAttribute[each].rgValue[0].cbData);
			}
			const PCCERT_CONTEXT fresh = CertCreateCertificateContext(X509_ASN_ENCODING, trust_lists_certificate, sizeof trust_lists_certificate);
			WCHAR got[32] = {0};
			DWORD room = sizeof got;
			note(" given %d", CertSetCertificateContextPropertiesFromCTLEntry(fresh, entry, 0));
			note(" %d", CertGetCertificateContextProperty(fresh, CERT_FRIENDLY_NAME_PROP_ID, got, &room));
			note(" %S", got);
			CertFreeCertificateContext(fresh);
		}
		note("\n");
		if (!step)
			CertSetCertificateContextProperty(certificate, CERT_FRIENDLY_NAME_PROP_ID, 0, &name);
	}
}

static void verified(PCCERT_CONTEXT certificate)
{
	char first[] = "1.2.3";
	char *ids[] = {first};
	CTL_USAGE usage = {1, ids};
	HCERTSTORE stores[] = {new_store()};
	CertAddEncodedCTLToStore(stores[0], BOTH, list_plain.data, list_plain.size, CERT_STORE_ADD_ALWAYS, NULL);
	for (int step = 0; step < 4; ++step) {
		CTL_VERIFY_USAGE_PARA how = {sizeof how};
		CTL_VERIFY_USAGE_STATUS status = {sizeof status};
		PCCTL_CONTEXT list = NULL;
		how.cCtlStore = step ? 1 : 0;
		how.rghCtlStore = stores;
		status.ppCtl = &list;
		status.dwError = UNSET;
		SetLastError(UNSET);
		note("usage %d", step);
		note(": %d", CertVerifyCTLUsage(BOTH, CTL_CERT_SUBJECT_TYPE, (void *)certificate, &usage, step == 2 ? CERT_VERIFY_NO_TIME_CHECK_FLAG : step == 3 ? CERT_VERIFY_TRUSTED_SIGNERS_FLAG : 0, &how, &status));
		note(" %lx", GetLastError());
		note(" status %lx", status.dwError);
		note(" flags %lx", status.dwFlags);
		note(" %s", which(list));
		note(" index %lu", status.dwCtlEntryIndex);
		note(" signer %d", status.ppSigner != NULL);
		note("\n");
		if (list)
			CertFreeCTLContext(list);
	}
	CertCloseStore(stores[0], 0);
}

void raven_entry(void)
{
	const PCCERT_CONTEXT certificate = CertCreateCertificateContext(X509_ASN_ENCODING, trust_lists_certificate, sizeof trust_lists_certificate);
	DWORD size = sizeof certificate_hash;
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CertGetCertificateContextProperty(certificate, CERT_SHA1_HASH_PROP_ID, certificate_hash, &size);
	list_of(&list_plain, &plain);
	list_of(&list_later, &later);
	list_of(&list_named, &named);
	list_of(&list_other, &other_name);
	list_of(&list_bare, &bare);
	list_of(&list_second, &second_use);
	contexts();
	created_context("created", CERT_STORE_CTL_CONTEXT, BOTH, 0);
	created_context("created without entries", CERT_STORE_CTL_CONTEXT, BOTH, CERT_CREATE_CONTEXT_NO_ENTRY_FLAG);
	created_context("created without a message", CERT_STORE_CTL_CONTEXT, BOTH, CERT_CREATE_CONTEXT_NO_HCRYPTMSG_FLAG);
	created_context("created sorted", CERT_STORE_CTL_CONTEXT, BOTH, CERT_CREATE_CONTEXT_SORTED_FLAG);
	created_context("created as 9", 9, BOTH, 0);
	properties();
	find_subjects("plain", &list_plain, certificate);
	find_subjects("other", &list_other, certificate);
	find_subjects("bare", &list_bare, certificate);
	placing();
	searches(certificate);
	serialized();
	coding();
	sorted_lists();
	queries();
	entries(certificate);
	verified(certificate);
	CertFreeCertificateContext(certificate);
	measured_end();
}
