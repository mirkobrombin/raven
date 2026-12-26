/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The values that agents and managers of the management protocol pass to one another. */
#ifndef RAVEN_SNMPVALUES_H
#define RAVEN_SNMPVALUES_H

#include <windows.h>

/* In 64-bit programs too a pointer follows the number before it without a gap. */
#pragma pack(push, 4)
typedef struct {
	BYTE *stream;
	UINT length;
	BOOL dynamic;
} AsnOctetString;

typedef struct {
	UINT idLength;
	UINT *ids;
} AsnObjectIdentifier;

typedef struct {
	BYTE asnType;
	union {
		LONG number;
		ULONG gauge;
		ULARGE_INTEGER counter64;
		AsnOctetString string;
		AsnObjectIdentifier object;
	} asnValue;
} AsnAny;

typedef struct {
	AsnObjectIdentifier name;
	AsnAny value;
} SnmpVarBind;

typedef struct {
	SnmpVarBind *list;
	UINT len;
} SnmpVarBindList;
#pragma pack(pop)

typedef INT SNMPAPI;
enum { SNMPAPI_ERROR, SNMPAPI_NOERROR };
enum { ASN_INTEGER = 2, ASN_BITS, ASN_OCTETSTRING, ASN_NULL, ASN_OBJECTIDENTIFIER, ASN_SEQUENCE = 0x30, ASN_IPADDRESS = 0x40, ASN_COUNTER32, ASN_GAUGE32,
	ASN_TIMETICKS, ASN_OPAQUE };
enum { SNMP_LOG_SILENT, SNMP_OUTPUT_TO_CONSOLE = 1, SNMP_OUTPUT_TO_DEBUGGER = 8, SNMP_MAX_OID_LEN = 128, SNMP_BERAPI_OVERFLOW = 12, SNMP_MEM_ALLOC_ERROR = 1 };

#endif
