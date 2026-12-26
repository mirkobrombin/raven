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

static void names(void)
{
	static const char *const texts[] = {"1.3.6.1.2.1.1", ".1.3.6.1.2.1.1", "", ".", "1", "1.3", "0.0", "1..3", "1.3.", "1.3.6.", "a", "1.a", "1.3a", "4294967295.1",
		"1.4294967296", "1.4294967295", "3.1", "1.40", "2.999", "1,3", " 1.3", "1.3 ", "1. 3", "+1.3", "0x1.3", "1.-3", "1.3.6.1.4.1.311.1.1.3.1.2", "01.03.006", "1.3x4", "9.9.9",
		"1.99999999999"};
	for (int at = 0; at < (int)ARRAYSIZE(texts); ++at) {
		smiOID name = {77, NULL};
		char text[128] = "untouched";
		const UINT made = SnmpStrToOid(texts[at], &name), error = last();
		note("name |%s|: %u error %u", texts[at], made, error);
		if (made) {
			note(" ");
			note_name(&name);
			const UINT back = SnmpOidToStr(&name, sizeof text, text);
			note(" back %u %s", back, text);
			SnmpFreeDescriptor(SNMP_SYNTAX_OID, (smiLPOPAQUE)&name);
		}
		note("\n");
	}
	smiOID name = {0}, other = {0};
	UINT answer = SnmpStrToOid(NULL, &name);
	note("no text: %u error %u\n", answer, last());
	answer = SnmpStrToOid("1.3.6.1.4.1.311", NULL);
	note("no name: %u error %u\n", answer, last());
	SnmpStrToOid("1.3.6.1.4.1.311", &name);
	for (UINT size = 0; size < 20; ++size) {
		char text[32];
		FillMemory(text, sizeof text, '#');
		text[31] = 0;
		answer = SnmpOidToStr(&name, size, text);
		const UINT error = last();
		note("room for %u: %u error %u |", size, answer, error);
		for (int at = 0; at < 20; ++at)
			note("%c", text[at] ? text[at] : '0');
		note("|\n");
	}
	answer = SnmpOidToStr(&name, 20, NULL);
	note("into nothing: %u error %u\n", answer, last());
	answer = SnmpOidToStr(NULL, 20, (LPSTR)&other);
	note("of nothing: %u error %u\n", answer, last());
	smiUINT32 ids[130] = {1, 3, 6};
	for (UINT count = 0; count < 131; count += count < 3 ? 1 : 127 - (count == 130) - (count == 129)) {
		static char long_text[4096];
		const smiOID given = {count, ids};
		answer = SnmpOidToStr(&given, sizeof long_text, long_text);
		const UINT error = last();
		note("%u numbers: %u error %u", count, answer, error);
		other.ptr = NULL;
		answer = SnmpOidCopy(&given, &other);
		const UINT copy_error = last();
		note(" copy %u error %u of %u\n", answer, copy_error, answer ? other.len : 0);
		if (answer)
			SnmpFreeDescriptor(SNMP_SYNTAX_OID, (smiLPOPAQUE)&other);
		if (count >= 129)
			break;
	}
	static const char *const pairs[][2] = {{"1.3.6", "1.3.6"}, {"1.3.6", "1.3.7"}, {"1.3.7", "1.3.6"}, {"1.3.6", "1.3.6.1"}, {"1.3.6.1", "1.3.6"},
		{"1.4294967295", "1.1"}, {"2.1", "1.3.6.1"}, {"1.3", "1.3.6.1.5"}, {"1.3.9.9", "1.3.2"}};
	for (int at = 0; at < (int)ARRAYSIZE(pairs); ++at)
		for (UINT most = 0; most < 6; ++most) {
			smiOID first, second;
			smiINT result = 99;
			SnmpStrToOid(pairs[at][0], &first);
			SnmpStrToOid(pairs[at][1], &second);
			answer = SnmpOidCompare(&first, &second, most, &result);
			const UINT error = last();
			note("%s and %s up to %u: %u error %u gives %d\n", pairs[at][0], pairs[at][1], most, answer, error, result);
			SnmpFreeDescriptor(SNMP_SYNTAX_OID, (smiLPOPAQUE)&first);
			SnmpFreeDescriptor(SNMP_SYNTAX_OID, (smiLPOPAQUE)&second);
		}
	smiINT result = 99;
	answer = SnmpOidCompare(&name, &name, 200, &result);
	note("compare up to 200: %u error %u %d\n", answer, last(), result);
	answer = SnmpOidCompare(NULL, &name, 0, &result);
	note("compare nothing: %u error %u\n", answer, last());
	answer = SnmpOidCompare(&name, &name, 0, NULL);
	note("compare into nothing: %u error %u\n", answer, last());
	answer = SnmpOidCopy(&name, NULL);
	note("copy into nothing: %u error %u\n", answer, last());
	answer = SnmpFreeDescriptor(SNMP_SYNTAX_OID, NULL);
	note("free nothing: %u error %u\n", answer, last());
	smiOCTETS empty = {0, NULL};
	answer = SnmpFreeDescriptor(SNMP_SYNTAX_OCTETS, &empty);
	note("free empty: %u error %u\n", answer, last());
	smiOCTETS number = {4, (smiLPBYTE)&result};
	answer = SnmpFreeDescriptor(SNMP_SYNTAX_INT, &number);
	note("free a number: %u error %u\n", answer, last());
}

/* ---- Sessions ---- */

static SNMPAPI_STATUS CALLBACK heard(HSNMP_SESSION from, HWND window, UINT message, WPARAM kind, LPARAM request, LPVOID data);

static void sessions(void)
{
	HSNMP_SESSION opened = SnmpOpen(NULL, 0);
	note("no window: %d error %u\n", opened != NULL, SnmpGetLastError(NULL));
	if (opened)
		SnmpClose(opened);
	opened = SnmpOpen((HWND)1, WM_USER);
	note("no such window: %d error %u\n", opened != NULL, SnmpGetLastError(NULL));
	if (opened)
		SnmpClose(opened);
	opened = SnmpOpen(GetDesktopWindow(), WM_USER);
	note("another's window: %d error %u\n", opened != NULL, SnmpGetLastError(NULL));
	if (opened)
		SnmpClose(opened);
	opened = SnmpCreateSession(NULL, 0, NULL, NULL);
	note("neither window nor function: %d error %u\n", opened != NULL, SnmpGetLastError(NULL));
	if (opened)
		SnmpClose(opened);
	opened = SnmpCreateSession(NULL, 5, heard, NULL);
	note("function and number: %d error %u\n", opened != NULL, SnmpGetLastError(NULL));
	if (opened)
		SnmpClose(opened);
	opened = SnmpCreateSession((HWND)1, 0, NULL, NULL);
	note("window without number: %d error %u\n", opened != NULL, SnmpGetLastError(NULL));
	if (opened)
		SnmpClose(opened);
	UINT answer = SnmpClose((HSNMP_SESSION)0x1234);
	note("close another: %u error %u\n", answer, SnmpGetLastError(NULL));
	answer = SnmpClose(NULL);
	note("close nothing: %u error %u\n", answer, SnmpGetLastError(NULL));
	answer = SnmpGetLastError((HSNMP_SESSION)0x1234);
	note("error of another: %u\n", answer);
	session = SnmpCreateSession(NULL, 0, heard, (LPVOID)0x4242);
	note("function: %d error %u\n", session != NULL, SnmpGetLastError(NULL));
}

/* ---- Lists of values ---- */

static void lists(void)
{
	static smiBYTE bytes[] = {1, 2, 0xff, 0}, address[] = {127, 0, 0, 1};
	static smiUINT32 ids[] = {1, 3, 6, 1, 2, 1, 1, 1, 0}, other_ids[] = {1, 3, 6, 1, 4, 1, 311};
	const smiOID name = {ARRAYSIZE(ids), ids};
	smiVALUE values[] = {{.syntax = SNMP_SYNTAX_INT, .value.sNumber = -5}, {.syntax = SNMP_SYNTAX_OCTETS, .value.string = {sizeof bytes, bytes}},
		{.syntax = SNMP_SYNTAX_NULL}, {.syntax = SNMP_SYNTAX_OID, .value.oid = {ARRAYSIZE(other_ids), other_ids}},
		{.syntax = SNMP_SYNTAX_IPADDR, .value.string = {4, address}}, {.syntax = SNMP_SYNTAX_CNTR32, .value.uNumber = 0xfffffff0},
		{.syntax = SNMP_SYNTAX_GAUGE32, .value.uNumber = 7}, {.syntax = SNMP_SYNTAX_TIMETICKS, .value.uNumber = 0x80000000},
		{.syntax = SNMP_SYNTAX_OPAQUE, .value.string = {3, bytes}}, {.syntax = SNMP_SYNTAX_CNTR64, .value.hNumber = {0x80000001, 2}},
		{.syntax = SNMP_SYNTAX_UINT32, .value.uNumber = 8}, {.syntax = SNMP_SYNTAX_NOSUCHOBJECT}, {.syntax = SNMP_SYNTAX_NOSUCHINSTANCE},
		{.syntax = SNMP_SYNTAX_ENDOFMIBVIEW}, {.syntax = SNMP_SYNTAX_BITS, .value.string = {2, bytes}}, {.syntax = SNMP_SYNTAX_NSAPADDR, .value.string = {2, bytes}},
		{.syntax = 0x77, .value.uNumber = 9}, {.syntax = SNMP_SYNTAX_OCTETS, .value.string = {0, NULL}}, {.syntax = SNMP_SYNTAX_OID, .value.oid = {0, NULL}}};
	for (int at = 0; at < (int)ARRAYSIZE(values); ++at) {
		const HSNMP_VBL list = SnmpCreateVbl(session, &name, &values[at]);
		const UINT error = last();
		note("list of %x: %d error %u", values[at].syntax, list != NULL, error);
		if (list) {
			note_list(list);
			SnmpFreeVbl(list);
		}
		note("\n");
	}
	HSNMP_VBL list = SnmpCreateVbl(session, &name, NULL);
	note("without a value: %d", list != NULL);
	note_list(list);
	note("\n");
	SnmpFreeVbl(list);
	list = SnmpCreateVbl(NULL, &name, NULL);
	note("without a session: %d error %u\n", list != NULL, SnmpGetLastError(NULL));
	list = SnmpCreateVbl(session, NULL, &values[0]);
	UINT error = last();
	note("a value without a name: %d error %u\n", list != NULL, error);
	if (list) {
		note_list(list);
		note("\n");
		SnmpFreeVbl(list);
	}
	list = SnmpCreateVbl(session, NULL, NULL);
	UINT answer = SnmpCountVbl(list);
	error = last();
	note("empty: %d count %u error %u\n", list != NULL, answer, error);
	for (UINT index = 0; index < 3; ++index) {
		smiOID got = {0};
		smiVALUE value = {0};
		answer = SnmpGetVb(list, index, &got, &value);
		error = last();
		note("value %u of none: %u error %u\n", index, answer, error);
	}
	answer = SnmpDeleteVb(list, 1);
	error = last();
	note("delete from none: %u error %u\n", answer, error);
	static const UINT places[] = {2, 1, 0, 0, 2, 9, 1};
	for (int at = 0; at < (int)ARRAYSIZE(places); ++at) {
		answer = SnmpSetVb(list, places[at], &name, &values[at]);
		error = last();
		note("put at %u: %u error %u", places[at], answer, error);
		note_list(list);
		note("\n");
	}
	const smiOID second = {ARRAYSIZE(other_ids), other_ids};
	answer = SnmpSetVb(list, 1, &second, NULL);
	error = last();
	note("a name alone: %u error %u", answer, error);
	note_list(list);
	answer = SnmpSetVb(list, 1, NULL, &values[0]);
	error = last();
	note("\na value alone: %u error %u", answer, error);
	note_list(list);
	answer = SnmpSetVb(list, 0, NULL, &values[0]);
	error = last();
	note("\na value alone at the end: %u error %u", answer, error);
	note_list(list);
	const HSNMP_VBL copy = SnmpDuplicateVbl(session, list);
	answer = SnmpDeleteVb(list, 1);
	error = last();
	note("\ndeleted: %u error %u", answer, error);
	note_list(list);
	note("\ncopy: %d", copy != NULL);
	note_list(copy);
	const HSNMP_VBL none = SnmpDuplicateVbl(NULL, list);
	note("\ncopy without a session: %d error %u\n", none != NULL, SnmpGetLastError(NULL));
	answer = SnmpGetVb(list, 1, NULL, NULL);
	error = last();
	note("into nothing: %u error %u\n", answer, error);
	answer = SnmpFreeVbl(copy);
	note("freed: %u\n", answer);
	answer = SnmpFreeVbl(copy);
	note("freed twice: %u error %u\n", answer, last());
	answer = SnmpCountVbl(NULL);
	note("count nothing: %u error %u\n", answer, last());
	SnmpFreeVbl(list);
}

/* ---- Messages before they are sent ---- */

static HSNMP_VBL one_value(int number)
{
	static smiUINT32 ids[] = {1, 3, 6, 1, 2, 1, 1, 3, 0};
	const smiOID name = {ARRAYSIZE(ids), ids};
	const smiVALUE value = {.syntax = SNMP_SYNTAX_INT, .value.sNumber = number};
	return SnmpCreateVbl(session, &name, &value);
}

static void pdus(void)
{
	static const int kinds[] = {SNMP_PDU_GET, SNMP_PDU_GETNEXT, SNMP_PDU_RESPONSE, SNMP_PDU_SET, SNMP_PDU_V1TRAP, SNMP_PDU_GETBULK, SNMP_PDU_INFORM, SNMP_PDU_TRAP,
		0, 5, 0xa8, -1};
	const HSNMP_VBL list = one_value(4);
	for (int at = 0; at < (int)ARRAYSIZE(kinds); ++at) {
		const HSNMP_PDU pdu = SnmpCreatePdu(session, kinds[at], 11, 3, 4, list);
		const UINT error = last();
		note("message %x: %d error %u", kinds[at], pdu != NULL, error);
		if (pdu) {
			note_pdu(pdu);
			SnmpFreePdu(pdu);
		}
		note("\n");
	}
	HSNMP_PDU pdu = SnmpCreatePdu(session, SNMP_PDU_GET, 0, 0, 0, NULL);
	smiINT32 request = 0;
	SnmpGetPduData(pdu, NULL, &request, NULL, NULL, NULL);
	note("without values: %d number given %d", pdu != NULL, request != 0);
	smiINT kind = SNMP_PDU_GETBULK, repeaters = 2, repetitions = 9;
	request = 55;
	UINT answer = SnmpSetPduData(pdu, &kind, &request, &repeaters, &repetitions, &list), error = last();
	note("\nset: %u error %u", answer, error);
	note_pdu(pdu);
	kind = 0x33;
	answer = SnmpSetPduData(pdu, &kind, NULL, NULL, NULL, NULL);
	error = last();
	note("\nset no kind: %u error %u", answer, error);
	kind = SNMP_PDU_GET;
	answer = SnmpSetPduData(pdu, &kind, NULL, &repeaters, &repetitions, NULL);
	error = last();
	note("\nset another kind: %u error %u", answer, error);
	note_pdu(pdu);
	answer = SnmpSetPduData(pdu, NULL, NULL, NULL, NULL, NULL);
	error = last();
	note("\nset nothing: %u error %u", answer, error);
	const HSNMP_PDU copy = SnmpDuplicatePdu(session, pdu);
	note("\ncopy: %d", copy != NULL);
	note_pdu(copy);
	answer = SnmpFreePdu(copy);
	note("\nfreed: %u", answer);
	answer = SnmpFreePdu(copy);
	note("\nfreed twice: %u error %u", answer, last());
	answer = SnmpGetPduData(copy, &kind, NULL, NULL, NULL, NULL);
	note("\nread after: %u error %u", answer, last());
	answer = SnmpGetPduData(pdu, NULL, NULL, NULL, NULL, NULL);
	error = last();
	note("\nread nothing: %u error %u\n", answer, error);
	const HSNMP_PDU bad = SnmpCreatePdu(session, SNMP_PDU_GET, 1, 0, 0, (HSNMP_VBL)0x7777);
	note("bad list: %d error %u\n", bad != NULL, last());
	SnmpFreePdu(pdu);
	SnmpFreeVbl(list);
}

/* ---- Computers and communities ---- */

static void entities(void)
{
	static const char *const texts[] = {"127.0.0.1", "10.1.2.3", "nothing.invalid", "", "1.2.3", "300.1.1.1", "public"};
	for (UINT mode = 0; mode < 3; ++mode) {
		SnmpSetTranslateMode(mode);
		for (int at = 0; at < (int)ARRAYSIZE(texts); ++at) {
			char text[80] = "untouched";
			if (!mode && at != 2 && at != 3)
				continue;
			const HSNMP_ENTITY entity = SnmpStrToEntity(session, texts[at]);
			UINT error = last();
			note("mode %u computer |%s|: %d error %u", mode, texts[at], entity != NULL, error);
			if (entity) {
				const UINT back = SnmpEntityToStr(entity, sizeof text, text);
				error = last();
				note(" back %u error %u %s", back, error, text);
				SnmpFreeEntity(entity);
			}
			note("\n");
		}
	}
	const HSNMP_ENTITY entity = SnmpStrToEntity(session, "10.1.2.3");
	for (UINT size = 0; size < 12; ++size) {
		char text[16];
		FillMemory(text, sizeof text, '#');
		text[15] = 0;
		const UINT back = SnmpEntityToStr(entity, size, text), error = last();
		note("room for %u: %u error %u |", size, back, error);
		for (int at = 0; at < 12; ++at)
			note("%c", text[at] ? text[at] : '0');
		note("|\n");
	}
	smiTIMETICKS policy = 7, actual = 7;
	UINT answer = SnmpGetTimeout(entity, &policy, &actual);
	note("waits: %u %u %u\n", answer, policy, actual);
	answer = SnmpSetTimeout(entity, 250);
	SnmpGetTimeout(entity, &policy, &actual);
	note("waits set: %u %u %u\n", answer, policy, actual);
	smiUINT32 retries = 7, made = 7;
	answer = SnmpGetRetry(entity, &retries, &made);
	note("tries: %u %u %u\n", answer, retries, made);
	answer = SnmpSetRetry(entity, 3);
	SnmpGetRetry(entity, &retries, &made);
	note("tries set: %u %u %u\n", answer, retries, made);
	answer = SnmpGetRetry(entity, NULL, NULL);
	note("tries into nothing: %u error %u\n", answer, last());
	answer = SnmpSetPort(entity, 1161);
	note("port: %u\n", answer);
	answer = SnmpSetPort(entity, 0x12345);
	UINT error = last();
	note("large port: %u error %u\n", answer, error);
	SnmpSetTranslateMode(SNMPAPI_TRANSLATED);
	char named[80] = "untouched";
	answer = SnmpEntityToStr(entity, sizeof named, named);
	note("translated: %u error %u %s\n", answer, last(), named);
	answer = SnmpEntityToStr(entity, sizeof named, NULL);
	note("into nothing: %u error %u\n", answer, last());
	answer = SnmpFreeEntity(entity);
	note("freed: %u\n", answer);
	answer = SnmpFreeEntity(entity);
	note("freed twice: %u error %u\n", answer, last());
	answer = SnmpSetTimeout(entity, 1);
	note("waits after: %u error %u\n", answer, last());
	answer = SnmpSetPort(entity, 1);
	note("port after: %u error %u\n", answer, last());
	static smiBYTE community[] = {'p', 'u', 'b', 0, 0xff};
	for (UINT count = 0; count <= sizeof community; count += 5) {
		const smiOCTETS given = {count, community};
		const HSNMP_CONTEXT context = SnmpStrToContext(session, &given);
		error = last();
		note("community of %u: %d error %u", count, context != NULL, error);
		if (context) {
			smiOCTETS back = {0};
			answer = SnmpContextToStr(context, &back);
			error = last();
			note(" back %u error %u %u:", answer, error, back.len);
			if (answer && back.ptr) {
				note_bytes(back.ptr, back.len);
				SnmpFreeDescriptor(SNMP_SYNTAX_OCTETS, &back);
			}
			answer = SnmpFreeContext(context);
			note(" freed %u", answer);
			answer = SnmpFreeContext(context);
			note(" twice %u error %u", answer, last());
		}
		note("\n");
	}
	const HSNMP_CONTEXT none = SnmpStrToContext(session, NULL);
	error = last();
	note("no community: %d error %u\n", none != NULL, error);
}

/* ---- Messages as bytes ---- */

static smiOCTETS copied(const smiOCTETS *given)
{
	static BYTE room[1024];
	const smiOCTETS made = {given->len, room};
	CopyMemory(room, given->ptr, given->len);
	return made;
}

static void bytes(void)
{
	static const int kinds[] = {SNMP_PDU_GET, SNMP_PDU_GETNEXT, SNMP_PDU_RESPONSE, SNMP_PDU_SET, SNMP_PDU_GETBULK, SNMP_PDU_INFORM, SNMP_PDU_TRAP, SNMP_PDU_V1TRAP};
	const smiOCTETS text = {6, (smiLPBYTE)"public"};
	const HSNMP_VBL list = one_value(-129);
	SnmpSetTranslateMode(SNMPAPI_TRANSLATED);
	const HSNMP_CONTEXT known = SnmpStrToContext(session, &text);
	note("public translated: %d\n", known != NULL);
	for (UINT mode = 1; mode < 3; ++mode) {
		SnmpSetTranslateMode(mode);
		const HSNMP_ENTITY here = SnmpStrToEntity(session, "127.0.0.1"), there = SnmpStrToEntity(session, "127.0.0.2");
		const HSNMP_CONTEXT context = SnmpStrToContext(session, &text);
		for (int at = 0; at < (int)ARRAYSIZE(kinds); ++at) {
			const HSNMP_PDU pdu = SnmpCreatePdu(session, kinds[at], 0x1234, 1, 2, list);
			smiOCTETS message = {0};
			UINT answer = SnmpEncodeMsg(session, here, there, context, pdu, &message);
			UINT error = last();
			note("mode %u message %x: %u error %u %u:", mode, kinds[at], answer, answer ? 0 : error, answer ? message.len : 0);
			if (answer) {
				note_bytes(message.ptr, message.len);
				HSNMP_ENTITY from = NULL, to = NULL;
				HSNMP_CONTEXT with = NULL;
				HSNMP_PDU read = NULL;
				const smiOCTETS copy = copied(&message);
				answer = SnmpDecodeMsg(session, &from, &to, &with, &read, &copy);
				error = last();
				note(" read %u error %u from %d to %d with %d", answer, answer ? 0 : error, from != NULL, to != NULL, with != NULL);
				if (answer) {
					note_pdu(read);
					SnmpFreePdu(read);
				}
				answer = SnmpFreeDescriptor(SNMP_SYNTAX_OCTETS, &message);
				note(" freed %u", answer);
			}
			note("\n");
			SnmpFreePdu(pdu);
		}
		SnmpFreeContext(context);
		SnmpFreeEntity(here);
		SnmpFreeEntity(there);
	}
	static smiBYTE damaged[][16] = {{0x30, 0x03, 0x02, 0x01, 0x00}, {0x30, 0x80}, {0x04, 0x00}, {0}};
	for (int at = 0; at < (int)ARRAYSIZE(damaged); ++at) {
		const smiOCTETS message = {at ? 2 : 5, damaged[at]};
		HSNMP_PDU read = NULL;
		const UINT answer = SnmpDecodeMsg(session, NULL, NULL, NULL, &read, &message);
		note("damaged %d: %u error %u\n", at, answer, last());
	}
	SnmpFreeVbl(list);
}

/* ---- Questions to an agent, which answers from its own list ---- */

static SOCKET agent;
static volatile LONG silent, asked;
static BYTE question[2048];
static volatile int question_size;
static HANDLE arrived;
static struct { HWND window; UINT message; WPARAM kind; LPARAM request; LPVOID data; BOOL same; } news;

static SNMPAPI_STATUS CALLBACK heard(HSNMP_SESSION from, HWND window, UINT message, WPARAM kind, LPARAM request, LPVOID data)
{
	news.window = window;
	news.message = message;
	news.kind = kind;
	news.request = request;
	news.data = data;
	news.same = from == session;
	SetEvent(arrived);
	return SNMPAPI_SUCCESS;
}

/* The answer is the question with another kind: 0xa2 stands where the kind is, after the version and the community. */
static DWORD WINAPI answer_questions(LPVOID unused)
{
	(void)unused;
	for (;;) {
		SOCKADDR_IN from;
		int size = sizeof from;
		const int got = recvfrom(agent, (char *)question, sizeof question, 0, (SOCKADDR *)&from, &size);
		if (got <= 0)
			return 0;
		question_size = got;
		InterlockedIncrement(&asked);
		if (silent)
			continue;
		BYTE reply[2048];
		CopyMemory(reply, question, got);
		const UINT kind = 2 + 3 + 2 + reply[6];
		reply[kind] = 0xa2;
		sendto(agent, (const char *)reply, got, 0, (const SOCKADDR *)&from, size);
	}
}

static void receive(const char *name)
{
	const DWORD waited = WaitForSingleObject(arrived, 8000);
	note("%s: told %d window %d message %u kind %u request %d data %x same %d", name, waited == WAIT_OBJECT_0, news.window != NULL, news.message, (UINT)news.kind,
		(int)news.request, (UINT)(UINT_PTR)news.data, news.same);
	HSNMP_ENTITY from = NULL, to = NULL;
	HSNMP_CONTEXT with = NULL;
	HSNMP_PDU pdu = NULL;
	UINT answer = SnmpRecvMsg(session, &from, &to, &with, &pdu);
	UINT error = last();
	note(" received %u error %u from %d to %d with %d", answer, answer ? 0 : error, from != NULL, to != NULL, with != NULL);
	if (answer) {
		char text[64] = "";
		smiOCTETS community = {0};
		SnmpEntityToStr(from, sizeof text, text);
		note(" from %s", text);
		if (to) {
			SnmpEntityToStr(to, sizeof text, text);
			note(" to %s", text);
		}
		SnmpContextToStr(with, &community);
		note(" community ");
		note_bytes(community.ptr, community.len);
		note_pdu(pdu);
		SnmpFreePdu(pdu);
	}
	answer = SnmpRecvMsg(session, &from, &to, &with, &pdu);
	error = last();
	note(" then %u error %u\n", answer, answer ? 0 : error);
}

static void questions(void)
{
	SOCKADDR_IN here = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	int size = sizeof here;
	arrived = CreateEventW(NULL, FALSE, FALSE, NULL);
	agent = socket(AF_INET, SOCK_DGRAM, 0);
	bind(agent, (SOCKADDR *)&here, sizeof here);
	getsockname(agent, (SOCKADDR *)&here, &size);
	const HANDLE thread = CreateThread(NULL, 0, answer_questions, NULL, 0, NULL);
	static const int kinds[] = {SNMP_PDU_GET, SNMP_PDU_GETNEXT, SNMP_PDU_SET, SNMP_PDU_GETBULK};
	const smiOCTETS text = {6, (smiLPBYTE)"public"};
	const HSNMP_VBL list = one_value(300);
	for (UINT mode = 1; mode < 3; ++mode) {
		SnmpSetTranslateMode(mode);
		const HSNMP_ENTITY there = SnmpStrToEntity(session, "127.0.0.1");
		const HSNMP_CONTEXT context = SnmpStrToContext(session, &text);
		SnmpSetPort(there, ntohs(here.sin_port));
		SnmpSetTimeout(there, 100);
		SnmpSetRetry(there, 1);
		for (int at = 0; at < (int)ARRAYSIZE(kinds); ++at) {
			char name[32];
			const HSNMP_PDU pdu = SnmpCreatePdu(session, kinds[at], 100 + at, 0, 0, list);
			ZeroMemory(&news, sizeof news);
			const UINT answer = SnmpSendMsg(session, NULL, there, context, pdu), error = last();
			note("mode %u send %x: %u error %u\n", mode, kinds[at], answer, answer ? 0 : error);
			wsprintfA(name, "mode %u answer to %x", mode, kinds[at]);
			if (answer) {
				receive(name);
				note("asked: ");
				note_bytes(question, question_size);
				note("\n");
			}
			SnmpFreePdu(pdu);
		}
		/* Nobody answers: the question is asked again, and then given up. */
		silent = TRUE;
		asked = 0;
		SnmpSetTimeout(there, 50);
		SnmpSetRetry(there, 2);
		const HSNMP_PDU pdu = SnmpCreatePdu(session, SNMP_PDU_GET, 200, 0, 0, list);
		ZeroMemory(&news, sizeof news);
		UINT answer = SnmpSendMsg(session, NULL, there, context, pdu);
		note("send to a silent one: %u\n", answer);
		receive("silence");
		note("asked %d times\n", asked);
		asked = 0;
		answer = SnmpSendMsg(session, NULL, there, context, pdu);
		answer = SnmpCancelMsg(session, 200);
		UINT error = last();
		note("cancelled: %u error %u", answer, answer ? 0 : error);
		answer = SnmpCancelMsg(session, 200);
		error = last();
		note(" again %u error %u", answer, answer ? 0 : error);
		note(" told %d\n", WaitForSingleObject(arrived, 1500) == WAIT_OBJECT_0);
		silent = FALSE;
		answer = SnmpSendMsg(session, NULL, NULL, context, pdu);
		note("send to nobody: %u error %u\n", answer, last());
		answer = SnmpSendMsg(session, NULL, there, NULL, pdu);
		error = last();
		note("send without a community: %u error %u\n", answer, answer ? 0 : error);
		if (answer)
			receive("no community");
		answer = SnmpSendMsg(session, NULL, there, context, NULL);
		note("send nothing: %u error %u\n", answer, last());
		SnmpFreePdu(pdu);
		SnmpFreeContext(context);
		SnmpFreeEntity(there);
	}
	SnmpFreeVbl(list);
	closesocket(agent);
	WaitForSingleObject(thread, 2000);
}

/* ---- Traps, sent to a port this program listens at ---- */

static void traps(void)
{
	static const BYTE old_trap[] = {0x30, 0x36, 0x02, 0x01, 0x00, 0x04, 0x06, 'p', 'u', 'b', 'l', 'i', 'c', 0xa4, 0x29, 0x06, 0x07, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82,
		0x37, 0x40, 0x04, 0x0a, 0x01, 0x02, 0x03, 0x02, 0x01, 0x06, 0x02, 0x01, 0x05, 0x43, 0x02, 0x01, 0x2c, 0x30, 0x0e, 0x30, 0x0c, 0x06, 0x08, 0x2b, 0x06, 0x01,
		0x02, 0x01, 0x01, 0x03, 0x00, 0x05, 0x00};
	static const BYTE new_trap[] = {0x30, 0x3f, 0x02, 0x01, 0x01, 0x04, 0x06, 'p', 'u', 'b', 'l', 'i', 'c', 0xa7, 0x32, 0x02, 0x01, 0x09, 0x02, 0x01, 0x00, 0x02, 0x01, 0x00,
		0x30, 0x27, 0x30, 0x0e, 0x06, 0x08, 0x2b, 0x06, 0x01, 0x02, 0x01, 0x01, 0x03, 0x00, 0x43, 0x02, 0x01, 0x2c, 0x30, 0x15, 0x06, 0x0a, 0x2b, 0x06, 0x01, 0x06, 0x03,
		0x01, 0x01, 0x04, 0x01, 0x00, 0x06, 0x07, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37};
	/* The names an old trap becomes don't depend on the mode. */
	SnmpSetTranslateMode(SNMPAPI_UNTRANSLATED_V1);
	SOCKET sender = socket(AF_INET, SOCK_DGRAM, 0), probe = socket(AF_INET, SOCK_DGRAM, 0);
	SOCKADDR_IN to = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	int size = sizeof to;
	bind(probe, (SOCKADDR *)&to, sizeof to);
	getsockname(probe, (SOCKADDR *)&to, &size);
	closesocket(probe);
	const HSNMP_ENTITY here = SnmpStrToEntity(session, "127.0.0.1");
	SnmpSetPort(here, ntohs(to.sin_port));
	UINT answer = SnmpListen(here, SNMPAPI_ON), error = last();
	note("listen: %u error %u\n", answer, answer ? 0 : error);
	answer = SnmpRegister(session, NULL, NULL, NULL, NULL, SNMPAPI_ON);
	error = last();
	note("register: %u error %u\n", answer, answer ? 0 : error);
	ZeroMemory(&news, sizeof news);
	sendto(sender, (const char *)new_trap, sizeof new_trap, 0, (const SOCKADDR *)&to, sizeof to);
	receive("new trap");
	ZeroMemory(&news, sizeof news);
	sendto(sender, (const char *)old_trap, sizeof old_trap, 0, (const SOCKADDR *)&to, sizeof to);
	receive("old trap");
	answer = SnmpRegister(session, NULL, NULL, NULL, NULL, SNMPAPI_OFF);
	error = last();
	note("unregister: %u error %u\n", answer, answer ? 0 : error);
	ZeroMemory(&news, sizeof news);
	sendto(sender, (const char *)new_trap, sizeof new_trap, 0, (const SOCKADDR *)&to, sizeof to);
	note("told after: %d\n", WaitForSingleObject(arrived, 500) == WAIT_OBJECT_0);
	receive("trap after");
	static smiUINT32 ids[] = {1, 3, 6, 1, 4, 1, 311}, others[] = {1, 3, 6, 1, 4, 1, 312};
	const smiOID wanted = {ARRAYSIZE(ids), ids}, other = {ARRAYSIZE(others), others};
	answer = SnmpRegister(session, NULL, here, NULL, &other, SNMPAPI_ON);
	error = last();
	note("register for another: %u error %u\n", answer, answer ? 0 : error);
	ZeroMemory(&news, sizeof news);
	sendto(sender, (const char *)new_trap, sizeof new_trap, 0, (const SOCKADDR *)&to, sizeof to);
	note("told: %d\n", WaitForSingleObject(arrived, 500) == WAIT_OBJECT_0);
	answer = SnmpRegister(session, NULL, NULL, NULL, &wanted, SNMPAPI_ON);
	error = last();
	note("register for this: %u error %u\n", answer, answer ? 0 : error);
	ZeroMemory(&news, sizeof news);
	sendto(sender, (const char *)new_trap, sizeof new_trap, 0, (const SOCKADDR *)&to, sizeof to);
	receive("trap wanted");
	answer = SnmpRegister(session, NULL, NULL, NULL, &wanted, 9);
	error = last();
	note("register badly: %u error %u\n", answer, answer ? 0 : error);
	answer = SnmpListen(here, SNMPAPI_OFF);
	error = last();
	note("listen no more: %u error %u\n", answer, answer ? 0 : error);
	answer = SnmpListen(here, 7);
	error = last();
	note("listen badly: %u error %u\n", answer, answer ? 0 : error);
	answer = SnmpListen(NULL, SNMPAPI_ON);
	note("listen for nobody: %u error %u\n", answer, last());
	SnmpFreeEntity(here);
	closesocket(sender);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	WSADATA data;
	WSAStartup(MAKEWORD(2, 2), &data);
	const HMODULE library = LoadLibraryA("wsnmp32.dll");
#define LOOK_UP(name) call_##name = (void *)GetProcAddress(library, #name);
	FUNCTIONS(LOOK_UP)
	before();
	sessions();
	names();
	lists();
	pdus();
	entities();
	bytes();
	questions();
	traps();
	const UINT closed = SnmpClose(session), error = SnmpGetLastError(NULL);
	note("closed: %u error %u\n", closed, closed ? 0 : error);
	const UINT ended = SnmpCleanup();
	note("ended: %u\n", ended);
	measured_end();
}
