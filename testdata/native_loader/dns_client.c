/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Names the computer knows on its own, asked for in each text form, messages written and read, and names compared and checked. Nothing
 * here needs a network. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
/* The header leaves out how this one is called. */
#define DnsValidateName_W undecorated_DnsValidateName_W
#include <windns.h>
#undef DnsValidateName_W

__declspec(dllimport) DNS_STATUS WINAPI DnsValidateName_W(LPCWSTR name, DNS_NAME_FORMAT format);

static union {
	DNS_MESSAGE_BUFFER message;
	BYTE bytes[512];
} buffer;

static int queries(void)
{
	PDNS_RECORDW wide = NULL;
	PDNS_RECORDA narrow = NULL;
	if (DnsQuery_W(L"localhost", DNS_TYPE_A, DNS_QUERY_STANDARD, NULL, (PDNS_RECORD *)&wide, NULL) || !wide)
		return 10;
	if (wide->wType != DNS_TYPE_A || wide->wDataLength != 4 || wide->Data.A.IpAddress != 0x0100007f || lstrcmpW(wide->pName, L"localhost") || wide->Flags.S.CharSet != 1)
		return 11;
	DnsRecordListFree(wide, DnsFreeRecordList);
	if (DnsQuery_A("localhost", DNS_TYPE_A, DNS_QUERY_STANDARD, NULL, (PDNS_RECORD *)&narrow, NULL) || lstrcmpA(narrow->pName, "localhost") || narrow->Flags.S.CharSet != 3)
		return 12;
	DnsFree(narrow, DnsFreeRecordList);
	return DnsQuery_W(L"not..a.name", DNS_TYPE_A, 0, NULL, (PDNS_RECORD *)&wide, NULL) && !wide ? 0 : 13;
}

static int messages(void)
{
	/* An alias of the name asked for and the mail server of its domain. */
	static const BYTE records[] = {0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 60, 0, 6, 3, 'w', 'e', 'b', 0xc0, 16, 0xc0, 16, 0, 15, 0, 1, 0, 0, 0, 60, 0, 4, 0, 10, 0xc0, 12};
	PDNS_RECORD found = NULL;
	DWORD size = 8;
	if (DnsWriteQuestionToBuffer_W(&buffer.message, &size, L"www.test.org", DNS_TYPE_A, 0x1234, TRUE) || GetLastError() != ERROR_INSUFFICIENT_BUFFER || size != 30)
		return 20;
	if (!DnsWriteQuestionToBuffer_W(&buffer.message, &size, L"www.test.org", DNS_TYPE_A, 0x1234, TRUE) || buffer.bytes[0] != 0x12 || buffer.bytes[5] != 1 || buffer.bytes[12] != 3)
		return 21;
	for (DWORD index = 0; index < sizeof records; ++index)
		buffer.bytes[size + index] = records[index];
	buffer.bytes[7] = 2;
	DNS_BYTE_FLIP_HEADER_COUNTS(&buffer.message.MessageHead);
	if (DnsExtractRecordsFromMessage_W(&buffer.message, (WORD)(size + sizeof records), &found) || !found || !found->pNext || found->pNext->pNext)
		return 22;
	{
		const DNS_RECORDW *alias = (const DNS_RECORDW *)found, *mail = alias->pNext;
		if (alias->wType != DNS_TYPE_CNAME || lstrcmpW(alias->Data.CNAME.pNameHost, L"web.test.org") || alias->dwTtl != 60)
			return 23;
		if (mail->wType != DNS_TYPE_MX || lstrcmpW(mail->pName, L"test.org") || mail->Data.MX.wPreference != 10 || lstrcmpW(mail->Data.MX.pNameExchange, L"www.test.org"))
			return 24;
	}
	DnsRecordListFree(found, DnsFreeRecordList);
	return 0;
}

int raven_entry(void)
{
	int failed;
	if ((failed = queries()) || (failed = messages()))
		return failed;
	if (!DnsNameCompare_W(L"Some.Name.", L"some.name") || DnsNameCompare_W(L"some.name", L"other.name"))
		return 30;
	if (DnsValidateName_W(L"some.name", DnsNameHostnameFull) || DnsValidateName_W(L"some_name", DnsNameDomain) != DNS_ERROR_NON_RFC_NAME || DnsValidateName_W(L"some name", DnsNameDomain) != DNS_ERROR_INVALID_NAME_CHAR)
		return 31;
	return 0;
}
