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

EXPORT SNMPAPI WINAPI SnmpUtilOidAppend(AsnObjectIdentifier *to, AsnObjectIdentifier *from)
{
	UINT *ids;
	if (!to)
		return SNMPAPI_ERROR;
	if (!from || !from->idLength)
		return SNMPAPI_NOERROR;
	if (to->idLength + from->idLength > SNMP_MAX_OID_LEN) {
		SetLastError(SNMP_BERAPI_OVERFLOW);
		return SNMPAPI_ERROR;
	}
	if (!(ids = SnmpUtilMemReAlloc(to->ids, (to->idLength + from->idLength) * sizeof *ids))) {
		SetLastError(SNMP_MEM_ALLOC_ERROR);
		return SNMPAPI_ERROR;
	}
	CopyMemory(ids + to->idLength, from->ids, from->idLength * sizeof *ids);
	to->ids = ids;
	to->idLength += from->idLength;
	return SNMPAPI_NOERROR;
}

EXPORT SNMPAPI WINAPI SnmpUtilOidNCmp(AsnObjectIdentifier *one, AsnObjectIdentifier *other, UINT count)
{
	if (!one || !other)
		return 0;
	for (UINT index = 0; index < count && index < min(one->idLength, other->idLength); ++index)
		if (one->ids[index] != other->ids[index])
			return one->ids[index] < other->ids[index] ? -1 : 1;
	if (min(count, one->idLength) == min(count, other->idLength))
		return 0;
	return one->idLength < other->idLength ? -1 : 1;
}

EXPORT SNMPAPI WINAPI SnmpUtilOidCmp(AsnObjectIdentifier *one, AsnObjectIdentifier *other)
{
	return one && other ? SnmpUtilOidNCmp(one, other, max(one->idLength, other->idLength)) : 0;
}

EXPORT VOID WINAPI SnmpUtilOidFree(AsnObjectIdentifier *oid)
{
	if (!oid)
		return;
	SnmpUtilMemFree(oid->ids);
	oid->ids = NULL;
	oid->idLength = 0;
}

/* The text is the library's own, until the next one. */
EXPORT LPSTR WINAPI SnmpUtilIdsToA(UINT *ids, UINT count)
{
	static char text[1024];
	int length = 0;
	if (!ids || !count)
		return lstrcpyA(text, "<null oid>");
	for (UINT index = 0; index < count; ++index) {
		if (length > (int)sizeof text - 20)
			break;
		length += wsprintfA(text + length, index ? ".%u" : "%u", ids[index]);
	}
	return text;
}

EXPORT LPSTR WINAPI SnmpUtilOidToA(AsnObjectIdentifier *oid) { return oid ? SnmpUtilIdsToA(oid->ids, oid->idLength) : SnmpUtilIdsToA(NULL, 0); }

static void print(const char *text)
{
	DWORD done;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &done, NULL);
}

EXPORT VOID WINAPI SnmpUtilPrintOid(AsnObjectIdentifier *oid) { print(SnmpUtilOidToA(oid)); }

/* ---- Octet strings ---- */

EXPORT SNMPAPI WINAPI SnmpUtilOctetsCpy(AsnOctetString *to, AsnOctetString *from)
{
	if (!to)
		return SNMPAPI_ERROR;
	to->stream = NULL;
	to->length = 0;
	to->dynamic = FALSE;
	if (!from || !from->stream || !from->length)
		return SNMPAPI_NOERROR;
	if (!(to->stream = SnmpUtilMemAlloc(from->length)))
		return SNMPAPI_ERROR;
	CopyMemory(to->stream, from->stream, from->length);
	to->length = from->length;
	to->dynamic = TRUE;
	return SNMPAPI_NOERROR;
}

EXPORT SNMPAPI WINAPI SnmpUtilOctetsNCmp(AsnOctetString *one, AsnOctetString *other, UINT count)
{
	if (!one || !other)
		return 0;
	for (UINT index = 0; index < count && index < min(one->length, other->length); ++index)
		if (one->stream[index] != other->stream[index])
			return one->stream[index] - other->stream[index];
	return 0;
}

EXPORT SNMPAPI WINAPI SnmpUtilOctetsCmp(AsnOctetString *one, AsnOctetString *other)
{
	INT order;
	if (!one || !other)
		return 0;
	order = SnmpUtilOctetsNCmp(one, other, min(one->length, other->length));
	return order ? order : one->length < other->length ? -1 : one->length > other->length;
}

EXPORT VOID WINAPI SnmpUtilOctetsFree(AsnOctetString *octets)
{
	if (!octets)
		return;
	if (octets->dynamic)
		SnmpUtilMemFree(octets->stream);
	octets->stream = NULL;
	octets->length = 0;
	octets->dynamic = FALSE;
}

/* ---- Values and bindings ---- */

EXPORT SNMPAPI WINAPI SnmpUtilAsnAnyCpy(AsnAny *to, AsnAny *from)
{
	if (!to || !from)
		return SNMPAPI_ERROR;
	*to = *from;
	switch (from->asnType) {
	case ASN_OBJECTIDENTIFIER:
		return SnmpUtilOidCpy(&to->asnValue.object, &from->asnValue.object);
	case ASN_OCTETSTRING:
	case ASN_BITS:
	case ASN_SEQUENCE:
	case ASN_IPADDRESS:
	case ASN_OPAQUE:
		return SnmpUtilOctetsCpy(&to->asnValue.string, &from->asnValue.string);
	}
	return SNMPAPI_NOERROR;
}

EXPORT VOID WINAPI SnmpUtilAsnAnyFree(AsnAny *any)
{
	if (!any)
		return;
	switch (any->asnType) {
	case ASN_OBJECTIDENTIFIER:
		SnmpUtilOidFree(&any->asnValue.object);
		break;
	case ASN_OCTETSTRING:
	case ASN_BITS:
	case ASN_SEQUENCE:
	case ASN_IPADDRESS:
	case ASN_OPAQUE:
		SnmpUtilOctetsFree(&any->asnValue.string);
		break;
	}
	any->asnType = ASN_NULL;
}

EXPORT VOID WINAPI SnmpUtilPrintAsnAny(AsnAny *any)
{
	char line[64];
	if (!any)
		return;
	switch (any->asnType) {
	case ASN_INTEGER:
		wsprintfA(line, "INTEGER: %ld\n", any->asnValue.number);
		break;
	case ASN_COUNTER32:
	case ASN_GAUGE32:
	case ASN_TIMETICKS:
		wsprintfA(line, "%s: %lu\n", any->asnType == ASN_COUNTER32 ? "Counter32" : any->asnType == ASN_GAUGE32 ? "Gauge32" : "TimeTicks", any->asnValue.gauge);
		break;
	case ASN_OBJECTIDENTIFIER:
		print("OBJECT IDENTIFIER: ");
		SnmpUtilPrintOid(&any->asnValue.object);
		lstrcpyA(line, "\n");
		break;
	case ASN_OCTETSTRING:
	case ASN_IPADDRESS:
	case ASN_OPAQUE:
	case ASN_BITS:
		print("OCTET STRING: ");
		for (UINT index = 0; index < any->asnValue.string.length; ++index) {
			wsprintfA(line, "%02x ", any->asnValue.string.stream[index]);
			print(line);
		}
		lstrcpyA(line, "\n");
		break;
	default:
		wsprintfA(line, "type 0x%02x\n", any->asnType);
	}
	print(line);
}

EXPORT SNMPAPI WINAPI SnmpUtilVarBindCpy(SnmpVarBind *to, SnmpVarBind *from)
{
	if (!to)
		return SNMPAPI_ERROR;
	ZeroMemory(to, sizeof *to);
	if (!from)
		return SNMPAPI_NOERROR;
	if (SnmpUtilOidCpy(&to->name, &from->name) && SnmpUtilAsnAnyCpy(&to->value, &from->value))
		return SNMPAPI_NOERROR;
	SnmpUtilOidFree(&to->name);
	return SNMPAPI_ERROR;
}

EXPORT VOID WINAPI SnmpUtilVarBindFree(SnmpVarBind *binding)
{
	if (!binding)
		return;
	SnmpUtilOidFree(&binding->name);
	SnmpUtilAsnAnyFree(&binding->value);
}

EXPORT VOID WINAPI SnmpUtilVarBindListFree(SnmpVarBindList *list)
{
	if (!list)
		return;
	for (UINT index = 0; index < list->len; ++index)
		SnmpUtilVarBindFree(&list->list[index]);
	SnmpUtilMemFree(list->list);
	list->list = NULL;
	list->len = 0;
}

EXPORT SNMPAPI WINAPI SnmpUtilVarBindListCpy(SnmpVarBindList *to, SnmpVarBindList *from)
{
	if (!to)
		return SNMPAPI_ERROR;
	to->list = NULL;
	to->len = 0;
	if (!from || !from->list)
		return SNMPAPI_NOERROR;
	if (!(to->list = SnmpUtilMemAlloc(from->len * sizeof *from->list)))
		return SNMPAPI_ERROR;
	for (; to->len < from->len; ++to->len)
		if (!SnmpUtilVarBindCpy(&to->list[to->len], &from->list[to->len])) {
			SnmpUtilVarBindListFree(to);
			return SNMPAPI_ERROR;
		}
	return SNMPAPI_NOERROR;
}

/* ---- The agent's time and messages ---- */

/* In hundredths of a second, as the protocol counts it. */
EXPORT DWORD WINAPI SnmpSvcGetUptime(void) { return (GetTickCount() - started) / 10; }
EXPORT DWORD WINAPI SnmpSvcInitUptime(void) { return started = GetTickCount(); }
EXPORT DWORD WINAPI SnmpSvcGetUptimeFromTime(DWORD time) { return (time - started) / 10; }
EXPORT VOID WINAPI SnmpSvcSetLogLevel(INT level) { log_level = level; }
EXPORT VOID WINAPI SnmpSvcSetLogType(INT type) { log_type = type; }

EXPORT VOID WINAPIV SnmpUtilDbgPrint(INT level, LPSTR format, ...)
{
	char text[1200];
	va_list list;
	if (level > log_level)
		return;
	va_start(list, format);
	wvsprintfA(text, format, list);
	va_end(list);
	if (log_type & SNMP_OUTPUT_TO_CONSOLE)
		print(text);
	if (log_type & SNMP_OUTPUT_TO_DEBUGGER)
		OutputDebugStringA(text);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		started = GetTickCount();
	return TRUE;
}
