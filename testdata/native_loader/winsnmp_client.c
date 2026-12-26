/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The other library for managers of the network: names, lists of values, messages as bytes, and questions to an agent and traps from it, which
 * this program plays itself on the loopback address. */
#include <winsock2.h>
#include <windows.h>
#include <winsnmp.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "winsnmp_answers.inc"
#endif

/* The compiler has no import library for this one, so its functions are looked up by name. */
#define FUNCTIONS(X) X(SnmpCancelMsg) X(SnmpCleanup) X(SnmpClose) X(SnmpContextToStr) X(SnmpCountVbl) X(SnmpCreatePdu) X(SnmpCreateSession) X(SnmpCreateVbl) \
	X(SnmpDecodeMsg) X(SnmpDeleteVb) X(SnmpDuplicatePdu) X(SnmpDuplicateVbl) X(SnmpEncodeMsg) X(SnmpEntityToStr) X(SnmpFreeContext) X(SnmpFreeDescriptor) \
	X(SnmpFreeEntity) X(SnmpFreePdu) X(SnmpFreeVbl) X(SnmpGetLastError) X(SnmpGetPduData) X(SnmpGetRetransmitMode) X(SnmpGetRetry) X(SnmpGetTimeout) \
	X(SnmpGetTranslateMode) X(SnmpGetVb) X(SnmpListen) X(SnmpOidCompare) X(SnmpOidCopy) X(SnmpOidToStr) X(SnmpOpen) X(SnmpRecvMsg) X(SnmpRegister) \
	X(SnmpSendMsg) X(SnmpSetPduData) X(SnmpSetPort) X(SnmpSetRetransmitMode) X(SnmpSetRetry) X(SnmpSetTimeout) X(SnmpSetTranslateMode) X(SnmpSetVb) \
	X(SnmpStartup) X(SnmpStrToContext) X(SnmpStrToEntity) X(SnmpStrToOid)
#define POINTER(name) static __typeof__(name) *call_##name;
FUNCTIONS(POINTER)
#define SnmpCancelMsg call_SnmpCancelMsg
#define SnmpCleanup call_SnmpCleanup
#define SnmpClose call_SnmpClose
#define SnmpContextToStr call_SnmpContextToStr
#define SnmpCountVbl call_SnmpCountVbl
#define SnmpCreatePdu call_SnmpCreatePdu
#define SnmpCreateSession call_SnmpCreateSession
#define SnmpCreateVbl call_SnmpCreateVbl
#define SnmpDecodeMsg call_SnmpDecodeMsg
#define SnmpDeleteVb call_SnmpDeleteVb
#define SnmpDuplicatePdu call_SnmpDuplicatePdu
#define SnmpDuplicateVbl call_SnmpDuplicateVbl
#define SnmpEncodeMsg call_SnmpEncodeMsg
#define SnmpEntityToStr call_SnmpEntityToStr
#define SnmpFreeContext call_SnmpFreeContext
#define SnmpFreeDescriptor call_SnmpFreeDescriptor
#define SnmpFreeEntity call_SnmpFreeEntity
#define SnmpFreePdu call_SnmpFreePdu
#define SnmpFreeVbl call_SnmpFreeVbl
#define SnmpGetLastError call_SnmpGetLastError
#define SnmpGetPduData call_SnmpGetPduData
#define SnmpGetRetransmitMode call_SnmpGetRetransmitMode
#define SnmpGetRetry call_SnmpGetRetry
#define SnmpGetTimeout call_SnmpGetTimeout
#define SnmpGetTranslateMode call_SnmpGetTranslateMode
#define SnmpGetVb call_SnmpGetVb
#define SnmpListen call_SnmpListen
#define SnmpOidCompare call_SnmpOidCompare
#define SnmpOidCopy call_SnmpOidCopy
#define SnmpOidToStr call_SnmpOidToStr
#define SnmpOpen call_SnmpOpen
#define SnmpRecvMsg call_SnmpRecvMsg
#define SnmpRegister call_SnmpRegister
#define SnmpSendMsg call_SnmpSendMsg
#define SnmpSetPduData call_SnmpSetPduData
#define SnmpSetPort call_SnmpSetPort
#define SnmpSetRetransmitMode call_SnmpSetRetransmitMode
#define SnmpSetRetry call_SnmpSetRetry
#define SnmpSetTimeout call_SnmpSetTimeout
#define SnmpSetTranslateMode call_SnmpSetTranslateMode
#define SnmpSetVb call_SnmpSetVb
#define SnmpStartup call_SnmpStartup
#define SnmpStrToContext call_SnmpStrToContext
#define SnmpStrToEntity call_SnmpStrToEntity
#define SnmpStrToOid call_SnmpStrToOid

static HSNMP_SESSION session;

static void note_name(const smiOID *name)
{
	note("%u:", name->len);
	for (UINT at = 0; at < name->len && name->ptr; ++at)
		note(at ? ".%u" : "%u", name->ptr[at]);
}

static void note_bytes(const BYTE *bytes, UINT count)
{
	for (UINT at = 0; at < count; ++at)
		note("%02x", bytes[at]);
}

static void note_value(const smiVALUE *value)
{
	note(" kind %x ", value->syntax);
	switch (value->syntax) {
	case SNMP_SYNTAX_OCTETS: case SNMP_SYNTAX_BITS: case SNMP_SYNTAX_IPADDR: case SNMP_SYNTAX_OPAQUE: case SNMP_SYNTAX_NSAPADDR:
		note("%u:", value->value.string.len);
		if (value->value.string.ptr)
			note_bytes(value->value.string.ptr, value->value.string.len);
		break;
	case SNMP_SYNTAX_OID:
		note_name(&value->value.oid);
		break;
	case SNMP_SYNTAX_CNTR64:
		note("%x:%x", value->value.hNumber.hipart, value->value.hNumber.lopart);
		break;
	case SNMP_SYNTAX_NULL: case SNMP_SYNTAX_NOSUCHOBJECT: case SNMP_SYNTAX_NOSUCHINSTANCE: case SNMP_SYNTAX_ENDOFMIBVIEW:
		break;
	default:
		note("%u", value->value.uNumber);
	}
}

static void note_list(HSNMP_VBL list)
{
	const UINT count = SnmpCountVbl(list);
	note(" %u values", count);
	for (UINT at = 1; at <= count && at < 40; ++at) {
		smiOID name = {0};
		smiVALUE value = {0};
		const UINT got = SnmpGetVb(list, at, &name, &value);
		note(" [%u ", got);
		note_name(&name);
		note_value(&value);
		note("]");
		SnmpFreeDescriptor(SNMP_SYNTAX_OID, (smiLPOPAQUE)&name);
		if (value.syntax == SNMP_SYNTAX_OID || value.syntax == SNMP_SYNTAX_OCTETS || value.syntax == SNMP_SYNTAX_IPADDR || value.syntax == SNMP_SYNTAX_OPAQUE)
			SnmpFreeDescriptor(value.syntax, &value.value.string);
	}
}

static void note_pdu(HSNMP_PDU pdu)
{
	smiINT kind = -9, status = -9, index = -9;
	smiINT32 request = -9;
	HSNMP_VBL list = NULL;
	const UINT got = SnmpGetPduData(pdu, &kind, &request, &status, &index, &list);
	note(" pdu %u kind %x request %d status %d index %d", got, kind, request, status, index);
	if (list) {
		note_list(list);
		SnmpFreeVbl(list);
	}
}

/* The last error of the session, and in the thousands the one that belongs to none. */
static UINT last(void)
{
	const UINT own = SnmpGetLastError(session);
	return own + 1000 * SnmpGetLastError(NULL);
}

/* ---- Before the library is started ---- */

static void before(void)
{
	smiUINT32 mode = 77, version[5] = {9, 9, 9, 9, 9};
	smiOID name = {0};
	UINT answer = SnmpGetTranslateMode(&mode);
	note("before: mode %u %u error %u\n", answer, mode, SnmpGetLastError(NULL));
	answer = SnmpStrToOid("1.3.6", &name);
	note("before: name %u error %u\n", answer, SnmpGetLastError(NULL));
	const HSNMP_SESSION opened = SnmpOpen(NULL, 0);
	note("before: session %d error %u\n", opened != NULL, SnmpGetLastError(NULL));
	const HSNMP_ENTITY entity = SnmpStrToEntity(NULL, "127.0.0.1");
	note("before: entity %d error %u\n", entity != NULL, SnmpGetLastError(NULL));
	answer = SnmpCleanup();
	note("before: cleanup %u error %u\n", answer, SnmpGetLastError(NULL));
	answer = SnmpStartup(NULL, NULL, NULL, NULL, NULL);
	note("start into nothing: %u error %u\n", answer, SnmpGetLastError(NULL));
	answer = SnmpCleanup();
	note("cleanup: %u error %u\n", answer, SnmpGetLastError(NULL));
	answer = SnmpStartup(&version[0], &version[1], &version[2], &version[3], &version[4]);
	note("start: %u version %u.%u level %u translation %u repeating %u\n", answer, version[0], version[1], version[2], version[3], version[4]);
	answer = SnmpStartup(&version[0], &version[1], &version[2], &version[3], &version[4]);
	note("start again: %u error %u\n", answer, SnmpGetLastError(NULL));
	answer = SnmpCleanup();
	note("cleanup: %u\n", answer);
	answer = SnmpStrToOid("1.3.6", &name);
	note("still started: %u error %u\n", answer, SnmpGetLastError(NULL));
	SnmpStartup(&version[0], &version[1], &version[2], &version[3], &version[4]);
	for (UINT wanted = 0; wanted < 5; ++wanted) {
		const UINT set = SnmpSetTranslateMode(wanted), set_error = SnmpGetLastError(NULL);
		answer = SnmpGetTranslateMode(&mode);
		note("translation %u: %u error %u then %u %u\n", wanted, set, set_error, answer, mode);
	}
	for (UINT wanted = 0; wanted < 3; ++wanted) {
		const UINT set = SnmpSetRetransmitMode(wanted), set_error = SnmpGetLastError(NULL);
		answer = SnmpGetRetransmitMode(&mode);
		note("repeating %u: %u error %u then %u %u\n", wanted, set, set_error, answer, mode);
	}
	answer = SnmpGetRetransmitMode(NULL);
	note("repeating into nothing: %u error %u\n", answer, SnmpGetLastError(NULL));
	SnmpSetTranslateMode(SNMPAPI_TRANSLATED);
	SnmpSetRetransmitMode(SNMPAPI_ON);
}

/* ---- Names ---- */
