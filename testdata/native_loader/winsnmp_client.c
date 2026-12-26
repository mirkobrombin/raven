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
