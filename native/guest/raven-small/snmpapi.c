/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* snmpapi.dll: the values that agents of the management protocol pass along: object identifiers, octet strings and lists of bindings. */
#include <windows.h>
#include <stdarg.h>

#define EXPORT __declspec(dllexport)

/* The structures lie as the compiler aligns them, which in a 64-bit program is not how the header of the cross compiler packs them. */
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

typedef INT SNMPAPI;
enum { SNMPAPI_ERROR, SNMPAPI_NOERROR };
enum { ASN_INTEGER = 2, ASN_BITS, ASN_OCTETSTRING, ASN_NULL, ASN_OBJECTIDENTIFIER, ASN_SEQUENCE = 0x30, ASN_IPADDRESS = 0x40, ASN_COUNTER32, ASN_GAUGE32,
	ASN_TIMETICKS, ASN_OPAQUE };
enum { SNMP_LOG_SILENT, SNMP_OUTPUT_TO_CONSOLE = 1, SNMP_OUTPUT_TO_DEBUGGER = 8, SNMP_MAX_OID_LEN = 128, SNMP_BERAPI_OVERFLOW = 12, SNMP_MEM_ALLOC_ERROR = 1 };

static INT log_level = SNMP_LOG_SILENT, log_type = SNMP_OUTPUT_TO_DEBUGGER;
static DWORD started;

EXPORT LPVOID WINAPI SnmpUtilMemAlloc(UINT size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
EXPORT LPVOID WINAPI SnmpUtilMemReAlloc(LPVOID memory, UINT size)
{
	return memory ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, memory, size) : SnmpUtilMemAlloc(size);
}
EXPORT VOID WINAPI SnmpUtilMemFree(LPVOID memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

/* ---- Object identifiers ---- */

EXPORT SNMPAPI WINAPI SnmpUtilOidCpy(AsnObjectIdentifier *to, AsnObjectIdentifier *from)
{
	if (!to)
		return SNMPAPI_ERROR;
	to->idLength = 0;
	to->ids = NULL;
	if (!from || !from->idLength)
		return SNMPAPI_NOERROR;
	if (!(to->ids = SnmpUtilMemAlloc(from->idLength * sizeof *from->ids)))
		return SNMPAPI_ERROR;
	CopyMemory(to->ids, from->ids, from->idLength * sizeof *from->ids);
	to->idLength = from->idLength;
	return SNMPAPI_NOERROR;
}
