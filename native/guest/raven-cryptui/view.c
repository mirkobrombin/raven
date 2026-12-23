/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The windows of cryptui.dll that show a certificate or a revocation list, and the memory and text helpers of the library. */
#include "cryptui.h"
#include "../raven-dialogs/template.h"

#define DETAILS 101

HINSTANCE this_module;

BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

void *allocate(SIZE_T size)
{
	void *const memory = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);

	if (!memory)
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	return memory;
}

void release(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

WCHAR *widen(const char *text)
{
	const int size = text ? MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0) : 0;
	WCHAR *const wide = size ? allocate(size * sizeof *wide) : NULL;

	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, size);
	return wide;
}

/* ---- texts ---- */

void add_text(struct text *to, const WCHAR *more)
{
	const DWORD length = lstrlenW(more);

	if (to->length + length + 1 > to->room) {
		const DWORD room = 2 * (to->length + length + 1);
		WCHAR *const data = allocate(room * sizeof *data);

		if (!data)
			return;
		if (to->data)
			lstrcpyW(data, to->data);
		release(to->data);
		to->data = data;
		to->room = room;
	}
	lstrcpyW(to->data + to->length, more);
	to->length += length;
}

void add_date(struct text *to, const FILETIME *when)
{
	WCHAR date[80];
	FILETIME local;
	SYSTEMTIME time;

	if (FileTimeToLocalFileTime(when, &local) && FileTimeToSystemTime(&local, &time) &&
		GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &time, NULL, date, ARRAYSIZE(date)))
		add_text(to, date);
}

void add_name(struct text *to, const CERT_CONTEXT *certificate, DWORD flags)
{
	const DWORD size = CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, flags, NULL, NULL, 0);
	WCHAR *const name = allocate(size * sizeof *name);

	if (name && CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, flags, NULL, name, size) > 1)
		add_text(to, name);
	release(name);
}

static void add_full_name(struct text *to, const WCHAR *label, const CERT_NAME_BLOB *name)
{
	const DWORD form = CERT_X500_NAME_STR | CERT_NAME_STR_CRLF_FLAG;
	const DWORD size = CertNameToStrW(X509_ASN_ENCODING, (CERT_NAME_BLOB *)name, form, NULL, 0);
	WCHAR *const text = allocate(size * sizeof *text);

	add_text(to, label);
	if (text && CertNameToStrW(X509_ASN_ENCODING, (CERT_NAME_BLOB *)name, form, text, size))
		add_text(to, text);
	add_text(to, L"\r\n\r\n");
	release(text);
}

static void add_byte(struct text *to, BYTE value)
{
	static const WCHAR digits[] = L"0123456789abcdef";
	const WCHAR text[] = {digits[value >> 4], digits[value & 15], 0};

	add_text(to, text);
}

static void add_number(struct text *to, const WCHAR *label, const CRYPT_INTEGER_BLOB *number)
{
	DWORD index;

	add_text(to, label);
	/* The least significant byte comes first in memory and last on paper. */
	for (index = number->cbData; index--;)
		add_byte(to, number->pbData[index]);
	add_text(to, L"\r\n");
}

/* ---- what is said of a certificate ---- */

static void add_trust(struct text *to, const CERT_CONTEXT *certificate, HCERTSTORE more, DWORD flags)
{
	static const struct {
		DWORD error;
		const WCHAR *text;
	} faults[] = {
		{CERT_TRUST_IS_REVOKED, L"This certificate has been revoked by the authority that issued it."},
		{CERT_TRUST_IS_NOT_TIME_VALID, L"This certificate has expired or is not valid yet."},
		{CERT_TRUST_IS_NOT_SIGNATURE_VALID, L"The signature of this certificate is not valid."},
		{CERT_TRUST_IS_UNTRUSTED_ROOT, L"The authority this certificate leads to is not trusted."},
		{CERT_TRUST_IS_PARTIAL_CHAIN, L"The issuer of this certificate could not be found."},
	};
	CERT_CHAIN_PARA wanted = {0};
	const CERT_CHAIN_CONTEXT *chain;
	const DWORD checks = flags & (CRYPTUI_ENABLE_REVOCATION_CHECKING | CRYPTUI_ENABLE_REVOCATION_CHECK_CHAIN) ?
		CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT : 0;
	DWORD index, error;

	wanted.cbSize = sizeof wanted;
	if (!CertGetCertificateChain(NULL, certificate, NULL, more, &wanted, checks, NULL, &chain)) {
		add_text(to, L"Whether this certificate can be trusted could not be checked.\r\n\r\n");
		return;
	}
	error = chain->TrustStatus.dwErrorStatus;
	if (flags & CRYPTUI_IGNORE_UNTRUSTED_ROOT)
		error &= ~(CERT_TRUST_IS_UNTRUSTED_ROOT | CERT_TRUST_IS_PARTIAL_CHAIN);
	CertFreeCertificateChain(chain);
	for (index = 0; index < ARRAYSIZE(faults) && !(error & faults[index].error); ++index)
		;
	add_text(to, index < ARRAYSIZE(faults) ? faults[index].text : error ? L"This certificate cannot be used for this purpose." : L"This certificate is valid.");
	add_text(to, L"\r\n\r\n");
}

static void add_uses(struct text *to, const CERT_CONTEXT *certificate)
{
	DWORD size = 0, index;
	CERT_ENHKEY_USAGE *uses;

	if (!CertGetEnhancedKeyUsage(certificate, 0, NULL, &size) || !(uses = allocate(size)))
		return;
	if (CertGetEnhancedKeyUsage(certificate, 0, uses, &size) && uses->cUsageIdentifier) {
		add_text(to, L"\r\nPurposes:\r\n");
		for (index = 0; index < uses->cUsageIdentifier; ++index) {
			const CRYPT_OID_INFO *const known = CryptFindOIDInfo(CRYPT_OID_INFO_OID_KEY, uses->rgpszUsageIdentifier[index], CRYPT_ENHKEY_USAGE_OID_GROUP_ID);
			WCHAR *const number = widen(uses->rgpszUsageIdentifier[index]);

			add_text(to, known && known->pwszName ? known->pwszName : number ? number : L"");
			add_text(to, L"\r\n");
			release(number);
		}
	}
	release(uses);
}
