/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* wsnmp32.dll: the WinSNMP library for managers of the network: names, lists of values, messages, and sessions that ask agents and hear what they
 * tell on their own. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stddef.h>
#include <string.h>
#include <winsnmp.h>
#include "snmpmessage.h"

#define EXPORT __declspec(dllexport)

enum { AGENT_PORT = 161, NOTICE_PORT = 162, LONGEST_MESSAGE = 65507, USUAL_TIMEOUT = 300, USUAL_RETRIES = 3 };

__declspec(dllimport) LPVOID WINAPI SnmpUtilMemAlloc(UINT size);
__declspec(dllimport) LPVOID WINAPI SnmpUtilMemReAlloc(LPVOID memory, UINT size);
__declspec(dllimport) VOID WINAPI SnmpUtilMemFree(LPVOID memory);

/* ---- What handles stand for ---- */

enum { OBJECT_SESSION = 1, OBJECT_ENTITY, OBJECT_CONTEXT, OBJECT_PDU, OBJECT_VBL };
/* The error of a handle that stands for nothing of its kind. */
static const BYTE missing[] = {0, SNMPAPI_SESSION_INVALID, SNMPAPI_ENTITY_INVALID, SNMPAPI_CONTEXT_INVALID, SNMPAPI_PDU_INVALID, SNMPAPI_VBL_INVALID};

typedef struct arrival {
	struct arrival *next;
	SOCKADDR_IN from;
	snmp_message message;
} arrival;

typedef struct object {
	BYTE kind;
	HANDLE handle, session;
	union {
		struct {
			HWND window;
			UINT message;
			SNMPAPI_CALLBACK heard;
			LPVOID data;
			SNMPAPI_STATUS error;
			arrival *first, **end;
		} session_of;
		struct {
			IN_ADDR address;
			WORD port;
			DWORD timeout, retries;
			SOCKET listening;
		} entity;
		AsnOctetString context;
		struct {
			INT kind, request, status, index;
			SnmpVarBindList values;
		} pdu;
		SnmpVarBindList values;
	};
} object;

/* A question on its way, with the number it has in the network; the program's own number comes back with the answer. */
typedef struct question {
	struct question *next;
	HANDLE session;
	LONG number, request;
	SOCKADDR_IN to;
	BYTE *bytes;
	UINT size;
	DWORD left, period;
	ULONGLONG due;
} question;

static CRITICAL_SECTION lock;
static BOOL started;
static SNMPAPI_STATUS last_error = SNMPAPI_NOT_INITIALIZED;
static UINT translation = SNMPAPI_UNTRANSLATED_V1, repeating = SNMPAPI_ON;
static object **objects;
static UINT object_room;
static question *questions;
static SOCKET asking = INVALID_SOCKET;
static HANDLE network_event;
static LONG last_number;

/* An error belongs to the session its object is of, and to the library. */
static SNMPAPI_STATUS fail(HANDLE session, SNMPAPI_STATUS error)
{
	const UINT_PTR at = (UINT_PTR)session - 1;
	if (session && at < object_room && objects[at] && objects[at]->kind == OBJECT_SESSION)
		objects[at]->session_of.error = error;
	last_error = error;
	return SNMPAPI_FAILURE;
}

static object *found(HANDLE handle, BYTE kind)
{
	const UINT_PTR at = (UINT_PTR)handle - 1;
	if (!started)
		fail(NULL, SNMPAPI_NOT_INITIALIZED);
	else if (!handle || at >= object_room || !objects[at] || objects[at]->kind != kind)
		fail(NULL, missing[kind]);
	else
		return objects[at];
	return NULL;
}

static object *make(HANDLE session, BYTE kind)
{
	object *made = SnmpUtilMemAlloc(sizeof *made);
	UINT at = 0;
	while (at < object_room && objects[at])
		++at;
	if (made && at == object_room) {
		const UINT room = object_room ? object_room * 2 : 32;
		object **const grown = SnmpUtilMemReAlloc(objects, room * sizeof *grown);
		if (grown) {
			ZeroMemory(grown + object_room, (room - object_room) * sizeof *grown);
			objects = grown;
			object_room = room;
		} else {
			SnmpUtilMemFree(made);
			made = NULL;
		}
	}
	if (!made) {
		fail(session, SNMPAPI_ALLOC_ERROR);
		return NULL;
	}
	made->kind = kind;
	made->handle = (HANDLE)(UINT_PTR)(at + 1);
	made->session = kind == OBJECT_SESSION ? made->handle : session;
	return objects[at] = made;
}

/* ---- Names and values ---- */

static BOOL is_text(UINT kind)
{
	return kind == SNMP_SYNTAX_OCTETS || kind == SNMP_SYNTAX_IPADDR || kind == SNMP_SYNTAX_OPAQUE || kind == SNMP_SYNTAX_NSAPADDR || kind == SNMP_SYNTAX_BITS;
}

static BOOL copy_text(AsnOctetString *to, const void *bytes, UINT count)
{
	ZeroMemory(to, sizeof *to);
	if (!count || !bytes)
		return TRUE;
	if (!(to->stream = SnmpUtilMemAlloc(count)))
		return FALSE;
	CopyMemory(to->stream, bytes, count);
	to->length = count;
	to->dynamic = TRUE;
	return TRUE;
}

static BOOL copy_name(AsnObjectIdentifier *to, const UINT *ids, UINT count)
{
	ZeroMemory(to, sizeof *to);
	if (!count || !ids)
		return TRUE;
	if (!(to->ids = SnmpUtilMemAlloc(count * sizeof *ids)))
		return FALSE;
	CopyMemory(to->ids, ids, count * sizeof *ids);
	to->idLength = count;
	return TRUE;
}

static void free_value(AsnAny *value)
{
	if (is_text(value->asnType))
		SnmpUtilMemFree(value->asnValue.string.stream);
	else if (value->asnType == SNMP_SYNTAX_OID)
		SnmpUtilMemFree(value->asnValue.object.ids);
	ZeroMemory(value, sizeof *value);
	value->asnType = SNMP_SYNTAX_NULL;
}

static void free_values(SnmpVarBindList *list)
{
	for (UINT at = 0; at < list->len; ++at) {
		SnmpUtilMemFree(list->list[at].name.ids);
		free_value(&list->list[at].value);
	}
	SnmpUtilMemFree(list->list);
	ZeroMemory(list, sizeof *list);
}

/* A value a program gives becomes one of ours; the answer is an error or SNMPAPI_SUCCESS. */
static SNMPAPI_STATUS take_value(AsnAny *to, const smiVALUE *value)
{
	BOOL copied = TRUE;
	ZeroMemory(to, sizeof *to);
	to->asnType = SNMP_SYNTAX_NULL;
	if (!value)
		return SNMPAPI_SUCCESS;
	switch (value->syntax) {
	case SNMP_SYNTAX_INT: case SNMP_SYNTAX_CNTR32: case SNMP_SYNTAX_GAUGE32: case SNMP_SYNTAX_TIMETICKS: case SNMP_SYNTAX_UINT32:
		to->asnValue.gauge = value->value.uNumber;
		break;
	case SNMP_SYNTAX_CNTR64:
		to->asnValue.counter64.HighPart = value->value.hNumber.hipart;
		to->asnValue.counter64.LowPart = value->value.hNumber.lopart;
		break;
	case SNMP_SYNTAX_OCTETS: case SNMP_SYNTAX_IPADDR: case SNMP_SYNTAX_OPAQUE: case SNMP_SYNTAX_NSAPADDR:
		copied = copy_text(&to->asnValue.string, value->value.string.ptr, value->value.string.len);
		break;
	case SNMP_SYNTAX_OID:
		copied = copy_name(&to->asnValue.object, (const UINT *)value->value.oid.ptr, value->value.oid.len);
		break;
	case SNMP_SYNTAX_NULL: case SNMP_SYNTAX_NOSUCHOBJECT: case SNMP_SYNTAX_NOSUCHINSTANCE: case SNMP_SYNTAX_ENDOFMIBVIEW:
		break;
	default:
		return SNMPAPI_SYNTAX_INVALID;
	}
	if (!copied)
		return SNMPAPI_ALLOC_ERROR;
	to->asnType = (BYTE)value->syntax;
	return SNMPAPI_SUCCESS;
}

static BOOL give_name(smiOID *to, const AsnObjectIdentifier *name)
{
	AsnObjectIdentifier copy;
	if (!copy_name(&copy, name->ids, name->idLength))
		return FALSE;
	to->len = copy.idLength;
	to->ptr = (smiLPUINT32)copy.ids;
	return TRUE;
}

static BOOL give_text(smiOCTETS *to, const AsnOctetString *text)
{
	AsnOctetString copy;
	if (!copy_text(&copy, text->stream, text->length))
		return FALSE;
	to->len = copy.length;
	to->ptr = copy.stream;
	return TRUE;
}

static BOOL give_value(smiVALUE *to, const AsnAny *value)
{
	to->syntax = value->asnType;
	if (is_text(value->asnType))
		return give_text(&to->value.string, &value->asnValue.string);
	if (value->asnType == SNMP_SYNTAX_OID)
		return give_name(&to->value.oid, &value->asnValue.object);
	if (value->asnType == SNMP_SYNTAX_CNTR64) {
		to->value.hNumber.hipart = value->asnValue.counter64.HighPart;
		to->value.hNumber.lopart = value->asnValue.counter64.LowPart;
	} else
		to->value.uNumber = value->asnValue.gauge;
	return TRUE;
}

static BOOL copy_values(SnmpVarBindList *to, const SnmpVarBindList *from)
{
	ZeroMemory(to, sizeof *to);
	if (!from->len)
		return TRUE;
	if (!(to->list = SnmpUtilMemAlloc(from->len * sizeof *to->list)))
		return FALSE;
	for (; to->len < from->len; ++to->len) {
		const SnmpVarBind *const given = &from->list[to->len];
		SnmpVarBind *const made = &to->list[to->len];
		BOOL copied = copy_name(&made->name, given->name.ids, given->name.idLength);
		made->value = given->value;
		if (is_text(given->value.asnType))
			copied = copy_text(&made->value.asnValue.string, given->value.asnValue.string.stream, given->value.asnValue.string.length) && copied;
		else if (given->value.asnType == SNMP_SYNTAX_OID)
			copied = copy_name(&made->value.asnValue.object, given->value.asnValue.object.ids, given->value.asnValue.object.idLength) && copied;
		if (!copied) {
			++to->len;
			free_values(to);
			return FALSE;
		}
	}
	return TRUE;
}

/* ---- The end of an object ---- */

static void free_arrival(arrival *one)
{
	free_values(&one->message.bindings);
	free_snmp_message(&one->message);
	SnmpUtilMemFree(one);
}

static void drop_questions(HANDLE session)
{
	for (question **at = &questions; *at;) {
		question *const one = *at;
		if (session && one->session != session) {
			at = &one->next;
			continue;
		}
		*at = one->next;
		SnmpUtilMemFree(one->bytes);
		SnmpUtilMemFree(one);
	}
}

static void discard(object *given)
{
	switch (given->kind) {
	case OBJECT_SESSION:
		for (arrival *one = given->session_of.first; one;) {
			arrival *const next = one->next;
			free_arrival(one);
			one = next;
		}
		drop_questions(given->handle);
		break;
	case OBJECT_ENTITY:
		if (given->entity.listening != INVALID_SOCKET)
			closesocket(given->entity.listening);
		break;
	case OBJECT_CONTEXT:
		SnmpUtilMemFree(given->context.stream);
		break;
	case OBJECT_PDU:
		free_values(&given->pdu.values);
		break;
	case OBJECT_VBL:
		free_values(&given->values);
	}
	objects[(UINT_PTR)given->handle - 1] = NULL;
	SnmpUtilMemFree(given);
}

static SNMPAPI_STATUS release(HANDLE handle, BYTE kind)
{
	object *given;
	EnterCriticalSection(&lock);
	if ((given = found(handle, kind)))
		discard(given);
	LeaveCriticalSection(&lock);
	return given ? SNMPAPI_SUCCESS : SNMPAPI_FAILURE;
}

/* ---- The library as a whole ---- */

EXPORT SNMPAPI_STATUS WINAPI SnmpStartup(smiLPUINT32 major, smiLPUINT32 minor, smiLPUINT32 level, smiLPUINT32 translate, smiLPUINT32 repeat)
{
	WSADATA data;
	EnterCriticalSection(&lock);
	if (!started) {
		WSAStartup(MAKEWORD(2, 2), &data);
		started = TRUE;
	}
	if (major)
		*major = 2;
	if (minor)
		*minor = 0;
	if (level)
		*level = SNMPAPI_V2_SUPPORT;
	if (translate)
		*translate = translation;
	if (repeat)
		*repeat = repeating;
	last_error = SNMPAPI_SUCCESS;
	LeaveCriticalSection(&lock);
	return SNMPAPI_SUCCESS;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpCleanup(void)
{
	SNMPAPI_STATUS ended = SNMPAPI_SUCCESS;
	EnterCriticalSection(&lock);
	if (!started)
		ended = fail(NULL, SNMPAPI_NOT_INITIALIZED);
	else {
		for (UINT at = 0; at < object_room; ++at)
			if (objects[at])
				discard(objects[at]);
		drop_questions(NULL);
		if (asking != INVALID_SOCKET)
			closesocket(asking);
		asking = INVALID_SOCKET;
		WSACleanup();
		started = FALSE;
		last_error = SNMPAPI_NOT_INITIALIZED;
	}
	LeaveCriticalSection(&lock);
	return ended;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpStartupEx(smiLPUINT32 major, smiLPUINT32 minor, smiLPUINT32 level, smiLPUINT32 translate, smiLPUINT32 repeat)
{
	return SnmpStartup(major, minor, level, translate, repeat);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpCleanupEx(void)
{
	return SnmpCleanup();
}

EXPORT SNMPAPI_STATUS WINAPI SnmpGetLastError(HSNMP_SESSION session)
{
	const UINT_PTR at = (UINT_PTR)session - 1;
	SNMPAPI_STATUS error;
	EnterCriticalSection(&lock);
	if (!session || !started)
		error = last_error;
	else if (at < object_room && objects[at] && objects[at]->kind == OBJECT_SESSION)
		error = objects[at]->session_of.error;
	else
		error = SNMPAPI_SESSION_INVALID;
	LeaveCriticalSection(&lock);
	return error;
}

static SNMPAPI_STATUS get_mode(const UINT *mode, smiLPUINT32 given)
{
	SNMPAPI_STATUS done = SNMPAPI_SUCCESS;
	EnterCriticalSection(&lock);
	if (!started)
		done = fail(NULL, SNMPAPI_NOT_INITIALIZED);
	else if (!given)
		done = fail(NULL, SNMPAPI_ALLOC_ERROR);
	else
		*given = *mode;
	LeaveCriticalSection(&lock);
	return done;
}

static SNMPAPI_STATUS set_mode(UINT *mode, UINT wanted, UINT highest)
{
	SNMPAPI_STATUS done = SNMPAPI_SUCCESS;
	EnterCriticalSection(&lock);
	if (!started)
		done = fail(NULL, SNMPAPI_NOT_INITIALIZED);
	else if (wanted > highest)
		done = fail(NULL, SNMPAPI_MODE_INVALID);
	else
		*mode = wanted;
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpGetTranslateMode(smiLPUINT32 mode)
{
	return get_mode(&translation, mode);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpSetTranslateMode(smiUINT32 mode)
{
	return set_mode(&translation, mode, SNMPAPI_UNTRANSLATED_V2);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpGetRetransmitMode(smiLPUINT32 mode)
{
	return get_mode(&repeating, mode);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpSetRetransmitMode(smiUINT32 mode)
{
	return set_mode(&repeating, mode, SNMPAPI_ON);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpGetVendorInfo(smiLPVENDORINFO vendor)
{
	if (!vendor)
		return fail(NULL, SNMPAPI_ALLOC_ERROR);
	ZeroMemory(vendor, sizeof *vendor);
	lstrcpynA(vendor->vendorName, "Raven", sizeof vendor->vendorName);
	lstrcpynA(vendor->vendorContact, "useraven.org", sizeof vendor->vendorContact);
	lstrcpynA(vendor->vendorVersionId, "1.0", sizeof vendor->vendorVersionId);
	lstrcpynA(vendor->vendorVersionDate, "2026", sizeof vendor->vendorVersionDate);
	return SNMPAPI_SUCCESS;
}

/* ---- Names as text ---- */

/* The functions of names belong to no session. */
static BOOL ready(void)
{
	if (!started)
		fail(NULL, SNMPAPI_NOT_INITIALIZED);
	return started;
}

/* Reads a number as the C library does: blanks and a sign may stand before it, and the empty text at the end is 0. */
static BOOL take_number(const char **text, UINT *number)
{
	const char *at = *text;
	BOOL negative;
	ULONGLONG value = 0;
	while (*at == ' ' || (*at >= '\t' && *at <= '\r'))
		++at;
	negative = *at == '-';
	if (negative || *at == '+')
		++at;
	if (*at < '0' || *at > '9') {
		*number = 0;
		return !**text;
	}
	for (; *at >= '0' && *at <= '9'; ++at)
		if ((value = value * 10 + (UINT)(*at - '0')) > MAXDWORD)
			return FALSE;
	*number = negative ? 0 - (UINT)value : (UINT)value;
	*text = at;
	return !*at || *at == '.';
}

EXPORT SNMPAPI_STATUS WINAPI SnmpStrToOid(LPCSTR text, smiLPOID name)
{
	UINT ids[MAXOBJIDSIZE], count = 0;
	AsnObjectIdentifier made;
	if (!ready())
		return SNMPAPI_FAILURE;
	if (!text)
		return fail(NULL, SNMPAPI_ALLOC_ERROR);
	if (!name)
		return fail(NULL, SNMPAPI_NOOP);
	if (*text == '.')
		++text;
	do
		if (count == ARRAYSIZE(ids) || !take_number(&text, &ids[count++]))
			return fail(NULL, SNMPAPI_OID_INVALID);
	while (*text++ == '.');
	if (count < 2)
		return fail(NULL, SNMPAPI_OID_INVALID);
	if (!copy_name(&made, ids, count))
		return fail(NULL, SNMPAPI_ALLOC_ERROR);
	name->len = count;
	name->ptr = (smiLPUINT32)made.ids;
	return count;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpOidToStr(smiLPCOID name, smiUINT32 size, LPSTR text)
{
	UINT used = 0;
	if (!ready())
		return SNMPAPI_FAILURE;
	if (!name)
		return fail(NULL, SNMPAPI_ALLOC_ERROR);
	if (!size)
		return fail(NULL, SNMPAPI_SIZE_INVALID);
	if (!text)
		return fail(NULL, SNMPAPI_NOOP);
	if (!name->len || !name->ptr || name->len > MAXOBJIDSIZE)
		return fail(NULL, SNMPAPI_OID_INVALID);
	/* A point follows every number, and the last one goes once all have found room. */
	for (UINT at = 0; at < name->len; ++at) {
		char number[16];
		const UINT length = (UINT)wsprintfA(number, "%u.", name->ptr[at]);
		lstrcpynA(text + used, number, (int)(size - used));
		if (length >= size - used)
			return fail(NULL, SNMPAPI_OUTPUT_TRUNCATED);
		used += length;
	}
	text[used - 1] = 0;
	return used;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpOidCopy(smiLPCOID from, smiLPOID to)
{
	AsnObjectIdentifier made;
	if (!ready())
		return SNMPAPI_FAILURE;
	if (!from)
		return fail(NULL, SNMPAPI_ALLOC_ERROR);
	if (!to)
		return fail(NULL, SNMPAPI_NOOP);
	if (!from->len || !from->ptr || from->len > MAXOBJIDSIZE)
		return fail(NULL, SNMPAPI_OID_INVALID);
	if (!copy_name(&made, (const UINT *)from->ptr, from->len))
		return fail(NULL, SNMPAPI_ALLOC_ERROR);
	to->len = made.idLength;
	to->ptr = (smiLPUINT32)made.ids;
	return to->len;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpOidCompare(smiLPCOID first, smiLPCOID second, smiUINT32 most, smiLPINT result)
{
	UINT first_count, second_count, at = 0;
	if (!ready())
		return SNMPAPI_FAILURE;
	if (!first || !second)
		return fail(NULL, SNMPAPI_ALLOC_ERROR);
	if (most > MAXOBJIDSIZE)
		return fail(NULL, SNMPAPI_SIZE_INVALID);
	if (!result)
		return fail(NULL, SNMPAPI_NOOP);
	first_count = most ? min(most, first->len) : first->len;
	second_count = most ? min(most, second->len) : second->len;
	while (at < first_count && at < second_count && first->ptr[at] == second->ptr[at])
		++at;
	/* How far the numbers, or the lengths, are from one another. */
	*result = at < first_count && at < second_count ? (smiINT)(first->ptr[at] - second->ptr[at]) : (smiINT)(first_count - second_count);
	return SNMPAPI_SUCCESS;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpFreeDescriptor(smiUINT32 kind, smiLPOPAQUE descriptor)
{
	if (!ready())
		return SNMPAPI_FAILURE;
	if (!is_text(kind) && kind != SNMP_SYNTAX_OID)
		return fail(NULL, descriptor ? SNMPAPI_SYNTAX_INVALID : SNMPAPI_OPERATION_INVALID);
	if (!descriptor || !descriptor->ptr || !descriptor->len)
		return fail(NULL, SNMPAPI_OPERATION_INVALID);
	SnmpUtilMemFree(descriptor->ptr);
	descriptor->ptr = NULL;
	descriptor->len = 0;
	return SNMPAPI_SUCCESS;
}

/* ---- Lists of values ---- */

static SNMPAPI_STATUS set_name(SnmpVarBind *binding, const smiOID *name)
{
	AsnObjectIdentifier made;
	if (!copy_name(&made, (const UINT *)name->ptr, name->len))
		return SNMPAPI_ALLOC_ERROR;
	SnmpUtilMemFree(binding->name.ids);
	binding->name = made;
	return SNMPAPI_SUCCESS;
}

/* Index 0 stands for a new value at the end. */
static SNMPAPI_STATUS put_value_at(object *list, UINT index, const smiOID *name, const smiVALUE *value)
{
	SnmpVarBind *binding;
	AsnAny made;
	SNMPAPI_STATUS done = take_value(&made, value);
	if (done != SNMPAPI_SUCCESS)
		return fail(list->session, done);
	if (!index) {
		SnmpVarBind *const grown = SnmpUtilMemReAlloc(list->values.list, (list->values.len + 1) * sizeof *grown);
		if (!grown) {
			free_value(&made);
			return fail(list->session, SNMPAPI_ALLOC_ERROR);
		}
		list->values.list = grown;
		index = ++list->values.len;
		ZeroMemory(&grown[index - 1], sizeof *grown);
		grown[index - 1].value.asnType = SNMP_SYNTAX_NULL;
	}
	binding = &list->values.list[index - 1];
	if (name && set_name(binding, name) != SNMPAPI_SUCCESS) {
		free_value(&made);
		return fail(list->session, SNMPAPI_ALLOC_ERROR);
	}
	free_value(&binding->value);
	binding->value = made;
	return index;
}

EXPORT HSNMP_VBL WINAPI SnmpCreateVbl(HSNMP_SESSION session, smiLPCOID name, smiLPCVALUE value)
{
	HANDLE handle = NULL;
	object *list;
	EnterCriticalSection(&lock);
	if (found(session, OBJECT_SESSION) && (list = make(session, OBJECT_VBL))) {
		handle = list->handle;
		if (name && !put_value_at(list, 0, name, value)) {
			discard(list);
			handle = NULL;
		}
	}
	LeaveCriticalSection(&lock);
	return handle;
}

EXPORT HSNMP_VBL WINAPI SnmpDuplicateVbl(HSNMP_SESSION session, HSNMP_VBL given)
{
	HANDLE handle = NULL;
	object *list, *made;
	EnterCriticalSection(&lock);
	if (found(session, OBJECT_SESSION) && (list = found(given, OBJECT_VBL)) && (made = make(session, OBJECT_VBL))) {
		if (copy_values(&made->values, &list->values))
			handle = made->handle;
		else {
			discard(made);
			fail(session, SNMPAPI_ALLOC_ERROR);
		}
	}
	LeaveCriticalSection(&lock);
	return handle;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpFreeVbl(HSNMP_VBL list)
{
	return release(list, OBJECT_VBL);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpCountVbl(HSNMP_VBL given)
{
	SNMPAPI_STATUS count = 0;
	object *list;
	EnterCriticalSection(&lock);
	if ((list = found(given, OBJECT_VBL)) && !(count = list->values.len))
		fail(list->session, SNMPAPI_NOOP);
	LeaveCriticalSection(&lock);
	return count;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpGetVb(HSNMP_VBL given, smiUINT32 index, smiLPOID name, smiLPVALUE value)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	object *list;
	EnterCriticalSection(&lock);
	if ((list = found(given, OBJECT_VBL))) {
		if (!index || index > list->values.len)
			fail(list->session, SNMPAPI_INDEX_INVALID);
		else if (!name && !value)
			fail(list->session, SNMPAPI_NOOP);
		else {
			const SnmpVarBind *const binding = &list->values.list[index - 1];
			if (name && !give_name(name, &binding->name))
				fail(list->session, SNMPAPI_ALLOC_ERROR);
			else if (value && !give_value(value, &binding->value)) {
				if (name)
					SnmpUtilMemFree(name->ptr);
				fail(list->session, SNMPAPI_ALLOC_ERROR);
			} else
				done = SNMPAPI_SUCCESS;
		}
	}
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpSetVb(HSNMP_VBL given, smiUINT32 index, smiLPCOID name, smiLPCVALUE value)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	object *list;
	EnterCriticalSection(&lock);
	if ((list = found(given, OBJECT_VBL))) {
		if (index > list->values.len)
			fail(list->session, SNMPAPI_INDEX_INVALID);
		else if (!index && !name)
			fail(list->session, SNMPAPI_ALLOC_ERROR);
		else if (!name && !value)
			fail(list->session, SNMPAPI_NOOP);
		else
			done = put_value_at(list, index, name, value);
	}
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpDeleteVb(HSNMP_VBL given, smiUINT32 index)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	object *list;
	EnterCriticalSection(&lock);
	if ((list = found(given, OBJECT_VBL))) {
		if (!index || index > list->values.len)
			fail(list->session, SNMPAPI_INDEX_INVALID);
		else {
			SnmpVarBind *const binding = &list->values.list[index - 1];
			SnmpUtilMemFree(binding->name.ids);
			free_value(&binding->value);
			MoveMemory(binding, binding + 1, (list->values.len - index) * sizeof *binding);
			--list->values.len;
			done = SNMPAPI_SUCCESS;
		}
	}
	LeaveCriticalSection(&lock);
	return done;
}

/* ---- Messages ---- */

static LONG next_number(void)
{
	/* Never 0, which asks for a number. */
	return last_number = last_number == MAXLONG ? 1 : last_number + 1;
}

EXPORT HSNMP_PDU WINAPI SnmpCreatePdu(HSNMP_SESSION session, smiINT kind, smiINT32 request, smiINT status, smiINT index, HSNMP_VBL given)
{
	HANDLE handle = NULL;
	object *list = NULL, *made;
	EnterCriticalSection(&lock);
	if (found(session, OBJECT_SESSION)) {
		if (!kind)
			kind = SNMP_PDU_GETNEXT;
		if (kind < SNMP_PDU_GET || kind > SNMP_PDU_TRAP || kind == SNMP_PDU_V1TRAP)
			fail(session, SNMPAPI_PDU_INVALID);
		else if (given && !(list = found(given, OBJECT_VBL)))
			fail(session, SNMPAPI_VBL_INVALID);
		else if ((made = make(session, OBJECT_PDU))) {
			made->pdu.kind = kind;
			made->pdu.request = request ? request : next_number();
			made->pdu.status = status;
			made->pdu.index = index;
			if (list && !copy_values(&made->pdu.values, &list->values)) {
				discard(made);
				fail(session, SNMPAPI_ALLOC_ERROR);
			} else
				handle = made->handle;
		}
	}
	LeaveCriticalSection(&lock);
	return handle;
}

EXPORT HSNMP_PDU WINAPI SnmpDuplicatePdu(HSNMP_SESSION session, HSNMP_PDU given)
{
	HANDLE handle = NULL;
	object *pdu, *made;
	EnterCriticalSection(&lock);
	if (found(session, OBJECT_SESSION) && (pdu = found(given, OBJECT_PDU)) && (made = make(session, OBJECT_PDU))) {
		made->pdu = pdu->pdu;
		if (copy_values(&made->pdu.values, &pdu->pdu.values))
			handle = made->handle;
		else {
			discard(made);
			fail(session, SNMPAPI_ALLOC_ERROR);
		}
	}
	LeaveCriticalSection(&lock);
	return handle;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpFreePdu(HSNMP_PDU pdu)
{
	return release(pdu, OBJECT_PDU);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpGetPduData(HSNMP_PDU given, smiLPINT kind, smiLPINT32 request, smiLPINT status, smiLPINT index, LPHSNMP_VBL values)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	object *pdu, *list;
	EnterCriticalSection(&lock);
	if ((pdu = found(given, OBJECT_PDU))) {
		if (!kind && !request && !status && !index && !values)
			fail(pdu->session, SNMPAPI_NOOP);
		else {
			done = SNMPAPI_SUCCESS;
			if (kind)
				*kind = pdu->pdu.kind;
			if (request)
				*request = pdu->pdu.request;
			if (status)
				*status = pdu->pdu.status;
			if (index)
				*index = pdu->pdu.index;
			if (values) {
				*values = NULL;
				if (!(list = make(pdu->session, OBJECT_VBL)))
					done = SNMPAPI_FAILURE;
				else if (!copy_values(&list->values, &pdu->pdu.values)) {
					discard(list);
					done = fail(pdu->session, SNMPAPI_ALLOC_ERROR);
				} else
					*values = list->handle;
			}
		}
	}
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpSetPduData(HSNMP_PDU given, const smiINT *kind, const smiINT32 *request, const smiINT *repeaters, const smiINT *repetitions,
	const HSNMP_VBL *values)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	object *pdu, *list = NULL;
	SnmpVarBindList copy;
	EnterCriticalSection(&lock);
	if ((pdu = found(given, OBJECT_PDU))) {
		if (!kind && !request && !repeaters && !repetitions && !values)
			fail(pdu->session, SNMPAPI_NOOP);
		else if (values && !(list = found(*values, OBJECT_VBL)))
			fail(pdu->session, SNMPAPI_VBL_INVALID);
		else if (list && !copy_values(&copy, &list->values))
			fail(pdu->session, SNMPAPI_ALLOC_ERROR);
		else {
			done = SNMPAPI_SUCCESS;
			if (kind)
				pdu->pdu.kind = *kind;
			if (request)
				pdu->pdu.request = *request;
			if (repeaters)
				pdu->pdu.status = *repeaters;
			if (repetitions)
				pdu->pdu.index = *repetitions;
			if (list) {
				free_values(&pdu->pdu.values);
				pdu->pdu.values = copy;
			}
		}
	}
	LeaveCriticalSection(&lock);
	return done;
}

/* ---- Computers and communities ---- */

EXPORT HSNMP_ENTITY WINAPI SnmpStrToEntity(HSNMP_SESSION session, LPCSTR text)
{
	const ADDRINFOA wanted = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM};
	ADDRINFOA *known = NULL;
	IN_ADDR address = {0};
	HANDLE handle = NULL;
	object *entity;
	BOOL usable, translated;
	EnterCriticalSection(&lock);
	usable = found(session, OBJECT_SESSION) != NULL;
	translated = translation == SNMPAPI_TRANSLATED;
	if (usable && (!text || !*text)) {
		fail(session, SNMPAPI_ALLOC_ERROR);
		usable = FALSE;
	}
	LeaveCriticalSection(&lock);
	if (!usable)
		return NULL;
	address.s_addr = inet_addr(text);
	/* Looking for a name takes its time, which the other threads don't wait for. */
	if (address.s_addr == INADDR_NONE && translated && !getaddrinfo(text, NULL, &wanted, &known) && known) {
		address = ((const SOCKADDR_IN *)known->ai_addr)->sin_addr;
		freeaddrinfo(known);
	}
	EnterCriticalSection(&lock);
	if (address.s_addr == INADDR_NONE)
		fail(session, translated ? SNMPAPI_ENTITY_UNKNOWN : SNMPAPI_FAILURE);
	else if (found(session, OBJECT_SESSION) && (entity = make(session, OBJECT_ENTITY))) {
		entity->entity.address = address;
		entity->entity.timeout = USUAL_TIMEOUT;
		entity->entity.retries = USUAL_RETRIES;
		entity->entity.listening = INVALID_SOCKET;
		handle = entity->handle;
	}
	LeaveCriticalSection(&lock);
	return handle;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpEntityToStr(HSNMP_ENTITY given, smiUINT32 size, LPSTR text)
{
	SOCKADDR_IN address = {.sin_family = AF_INET};
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	char name[NI_MAXHOST];
	HANDLE session = NULL;
	object *entity;
	BOOL usable = FALSE, translated;
	EnterCriticalSection(&lock);
	translated = translation == SNMPAPI_TRANSLATED;
	if ((entity = found(given, OBJECT_ENTITY))) {
		session = entity->session;
		address.sin_addr = entity->entity.address;
		if (!text)
			fail(session, SNMPAPI_ALLOC_ERROR);
		else if (!size)
			fail(session, SNMPAPI_SIZE_INVALID);
		else
			usable = TRUE;
	}
	LeaveCriticalSection(&lock);
	if (!usable)
		return SNMPAPI_FAILURE;
	if (!translated || getnameinfo((const SOCKADDR *)&address, sizeof address, name, sizeof name, NULL, 0, NI_NAMEREQD)) {
		const BYTE *const part = (const BYTE *)&address.sin_addr;
		wsprintfA(name, "%u.%u.%u.%u", part[0], part[1], part[2], part[3]);
	}
	lstrcpynA(text, name, (int)min(size, MAXLONG));
	EnterCriticalSection(&lock);
	if ((UINT)lstrlenA(name) < size)
		done = (UINT)lstrlenA(name) + 1;
	else
		fail(session, SNMPAPI_OUTPUT_TRUNCATED);
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpFreeEntity(HSNMP_ENTITY entity)
{
	return release(entity, OBJECT_ENTITY);
}

/* The policy is what the program set; what the network really takes is never measured. */
static SNMPAPI_STATUS get_policy(HANDLE given, size_t field, smiLPUINT32 policy, smiLPUINT32 actual)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	object *entity;
	EnterCriticalSection(&lock);
	if ((entity = found(given, OBJECT_ENTITY))) {
		if (!policy && !actual)
			fail(entity->session, SNMPAPI_NOOP);
		else
			done = SNMPAPI_SUCCESS;
		if (policy)
			*policy = *(const DWORD *)((const BYTE *)entity + field);
		if (actual)
			*actual = 0;
	}
	LeaveCriticalSection(&lock);
	return done;
}

static SNMPAPI_STATUS set_policy(HANDLE given, size_t field, DWORD policy)
{
	object *entity;
	EnterCriticalSection(&lock);
	if ((entity = found(given, OBJECT_ENTITY)))
		*(DWORD *)((BYTE *)entity + field) = policy;
	LeaveCriticalSection(&lock);
	return entity ? SNMPAPI_SUCCESS : SNMPAPI_FAILURE;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpGetTimeout(HSNMP_ENTITY entity, smiLPTIMETICKS policy, smiLPTIMETICKS actual)
{
	return get_policy(entity, offsetof(object, entity.timeout), policy, actual);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpSetTimeout(HSNMP_ENTITY entity, smiTIMETICKS policy)
{
	return set_policy(entity, offsetof(object, entity.timeout), policy);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpGetRetry(HSNMP_ENTITY entity, smiLPUINT32 policy, smiLPUINT32 actual)
{
	return get_policy(entity, offsetof(object, entity.retries), policy, actual);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpSetRetry(HSNMP_ENTITY entity, smiUINT32 policy)
{
	return set_policy(entity, offsetof(object, entity.retries), policy);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpSetPort(HSNMP_ENTITY given, UINT port)
{
	object *entity;
	EnterCriticalSection(&lock);
	if ((entity = found(given, OBJECT_ENTITY)))
		entity->entity.port = (WORD)port;
	LeaveCriticalSection(&lock);
	return entity ? SNMPAPI_SUCCESS : SNMPAPI_FAILURE;
}

EXPORT HSNMP_CONTEXT WINAPI SnmpStrToContext(HSNMP_SESSION session, smiLPCOCTETS text)
{
	HANDLE handle = NULL;
	object *context;
	EnterCriticalSection(&lock);
	if (found(session, OBJECT_SESSION)) {
		if (!text)
			fail(session, SNMPAPI_ALLOC_ERROR);
		/* Nobody told this computer what the names of communities to be translated stand for. */
		else if (text->len && translation == SNMPAPI_TRANSLATED)
			fail(session, SNMPAPI_CONTEXT_UNKNOWN);
		else if ((context = make(session, OBJECT_CONTEXT))) {
			if (copy_text(&context->context, text->ptr, text->len))
				handle = context->handle;
			else {
				discard(context);
				fail(session, SNMPAPI_ALLOC_ERROR);
			}
		}
	}
	LeaveCriticalSection(&lock);
	return handle;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpContextToStr(HSNMP_CONTEXT given, smiLPOCTETS text)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	object *context;
	EnterCriticalSection(&lock);
	if ((context = found(given, OBJECT_CONTEXT))) {
		if (!text)
			fail(context->session, SNMPAPI_NOOP);
		else if (!give_text(text, &context->context))
			fail(context->session, SNMPAPI_ALLOC_ERROR);
		else
			done = SNMPAPI_SUCCESS;
	}
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpFreeContext(HSNMP_CONTEXT context)
{
	return release(context, OBJECT_CONTEXT);
}

/* ---- Messages as bytes ---- */

/* The bytes of a message, which the caller frees; `number` is the one it has in the network. */
static BYTE *bytes_of(const object *context, const object *pdu, LONG number, UINT *size)
{
	snmp_message message = {.community = context->context, .kind = (BYTE)pdu->pdu.kind, .request = number, .status = pdu->pdu.status, .index = pdu->pdu.index,
		.bindings = pdu->pdu.values};
	BYTE *const room = SnmpUtilMemAlloc(LONGEST_MESSAGE);
	BYTE *written;
	if (!room)
		return NULL;
	/* What the first version has no message for goes as one of the second, but for the question for many values. */
	message.version = translation == SNMPAPI_UNTRANSLATED_V2 || message.kind == SNMP_PDU_INFORM || message.kind == SNMP_PDU_TRAP;
	if (!message.version && message.kind == SNMP_PDU_GETBULK)
		message.kind = SNMP_PDU_GETNEXT;
	if ((written = write_snmp_message(&message, room, LONGEST_MESSAGE, size))) {
		MoveMemory(room, written, *size);
		return room;
	}
	SnmpUtilMemFree(room);
	return NULL;
}

/* What was read becomes the program's, as a message and a community. */
static BOOL give_message(HANDLE session, snmp_message *message, LPHSNMP_CONTEXT with, LPHSNMP_PDU given)
{
	object *const pdu = make(session, OBJECT_PDU), *const context = make(session, OBJECT_CONTEXT);
	if (!pdu || !context) {
		if (pdu)
			discard(pdu);
		return FALSE;
	}
	pdu->pdu.kind = message->kind;
	pdu->pdu.request = message->request;
	pdu->pdu.status = message->status;
	pdu->pdu.index = message->index;
	pdu->pdu.values = message->bindings;
	context->context = message->community;
	ZeroMemory(&message->bindings, sizeof message->bindings);
	ZeroMemory(&message->community, sizeof message->community);
	if (with)
		*with = context->handle;
	else
		discard(context);
	if (given)
		*given = pdu->handle;
	else
		discard(pdu);
	return TRUE;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpEncodeMsg(HSNMP_SESSION session, HSNMP_ENTITY from, HSNMP_ENTITY to, HSNMP_CONTEXT with, HSNMP_PDU given, smiLPOCTETS bytes)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	const object *context, *pdu;
	BYTE *written;
	UINT size;
	(void)from, (void)to;
	EnterCriticalSection(&lock);
	if (found(session, OBJECT_SESSION)) {
		if (!(context = found(with, OBJECT_CONTEXT)))
			fail(session, SNMPAPI_CONTEXT_INVALID);
		else if (!(pdu = found(given, OBJECT_PDU)))
			fail(session, SNMPAPI_PDU_INVALID);
		else if (!bytes)
			fail(session, SNMPAPI_ALLOC_ERROR);
		else if (!(written = bytes_of(context, pdu, pdu->pdu.request, &size)))
			fail(session, SNMPAPI_PDU_INVALID);
		else {
			bytes->ptr = written;
			done = bytes->len = size;
		}
	}
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpDecodeMsg(HSNMP_SESSION session, LPHSNMP_ENTITY from, LPHSNMP_ENTITY to, LPHSNMP_CONTEXT with, LPHSNMP_PDU given,
	smiLPCOCTETS bytes)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	snmp_message message;
	EnterCriticalSection(&lock);
	if (found(session, OBJECT_SESSION)) {
		if (!bytes || !bytes->ptr)
			fail(session, SNMPAPI_ALLOC_ERROR);
		else {
			if (!read_snmp_message(bytes->ptr, bytes->len, &message))
				fail(session, SNMPAPI_MESSAGE_INVALID);
			else if (give_message(session, &message, with, given)) {
				/* The bytes don't say whom they came from. */
				if (from)
					*from = NULL;
				if (to)
					*to = NULL;
				fail(session, SNMPAPI_SUCCESS);
				done = bytes->len;
			}
			free_snmp_message(&message);
		}
	}
	LeaveCriticalSection(&lock);
	return done;
}

/* ---- The network ---- */

/* Tells a program, without the lock, what its session has for it. */
static void tell(HANDLE handle, WPARAM what, LPARAM request)
{
	object *session;
	SNMPAPI_CALLBACK heard = NULL;
	LPVOID data = NULL;
	HWND window = NULL;
	UINT message = 0;
	EnterCriticalSection(&lock);
	if ((session = started ? found(handle, OBJECT_SESSION) : NULL)) {
		heard = session->session_of.heard;
		data = session->session_of.data;
		window = session->session_of.window;
		message = session->session_of.message;
	}
	LeaveCriticalSection(&lock);
	if (heard)
		heard(handle, window, message, what, request, data);
	else if (window)
		PostMessageW(window, message, what, request);
}

/* Puts a message where SnmpRecvMsg finds it; the message becomes the session's. */
static BOOL keep(object *session, snmp_message *message, const SOCKADDR_IN *from)
{
	arrival *const one = SnmpUtilMemAlloc(sizeof *one);
	if (!one)
		return FALSE;
	one->message = *message;
	one->from = *from;
	ZeroMemory(message, sizeof *message);
	*session->session_of.end = one;
	session->session_of.end = &one->next;
	return TRUE;
}

/* Reads one datagram; FALSE when none is there. */
static BOOL hear(SOCKET socket, BYTE *buffer)
{
	SOCKADDR_IN from;
	int from_size = sizeof from;
	const int size = recvfrom(socket, (char *)buffer, LONGEST_MESSAGE, 0, (SOCKADDR *)&from, &from_size);
	HANDLE told = NULL;
	LPARAM request = 0;
	snmp_message message;
	/* A computer that isn't there answers with an error of the network, after which the next datagram may wait. */
	if (size < 0)
		return WSAGetLastError() == WSAECONNRESET || WSAGetLastError() == WSAEMSGSIZE;
	if (!read_snmp_message(buffer, (UINT)size, &message)) {
		free_snmp_message(&message);
		return TRUE;
	}
	if (message.kind == SNMP_PDU_RESPONSE) {
		for (question **at = &questions; *at; at = &(*at)->next) {
			question *const one = *at;
			object *const session = one->number == message.request ? found(one->session, OBJECT_SESSION) : NULL;
			if (!session)
				continue;
			request = message.request = one->request;
			if (keep(session, &message, &from))
				told = session->handle;
			*at = one->next;
			SnmpUtilMemFree(one->bytes);
			SnmpUtilMemFree(one);
			break;
		}
		free_snmp_message(&message);
		if (told) {
			LeaveCriticalSection(&lock);
			tell(told, 0, request);
			EnterCriticalSection(&lock);
		}
		return TRUE;
	}
	free_snmp_message(&message);
	/* Every session hears what agents tell on their own; each gets a message of its own. */
	for (UINT at = 0; at < object_room; ++at) {
		if (!objects[at] || objects[at]->kind != OBJECT_SESSION)
			continue;
		if (read_snmp_message(buffer, (UINT)size, &message) && (message.kind == SNMP_PDU_V1TRAP || message.kind == SNMP_PDU_TRAP || message.kind == SNMP_PDU_INFORM)) {
			request = message.request;
			told = keep(objects[at], &message, &from) ? objects[at]->handle : NULL;
			if (told) {
				LeaveCriticalSection(&lock);
				tell(told, 0, request);
				EnterCriticalSection(&lock);
			}
		}
		free_snmp_message(&message);
	}
	return TRUE;
}

/* Asks again what nobody answered in time, and gives up what was asked often enough; the answer is how long to wait for the next. */
static DWORD repeat_questions(void)
{
	const ULONGLONG now = GetTickCount64();
	ULONGLONG next = ~0ULL;
	for (question **at = &questions; *at;) {
		question *const one = *at;
		if (one->due <= now) {
			if (!one->left) {
				const HANDLE session = one->session;
				const LONG request = one->request;
				*at = one->next;
				SnmpUtilMemFree(one->bytes);
				SnmpUtilMemFree(one);
				LeaveCriticalSection(&lock);
				tell(session, SNMPAPI_TL_TIMEOUT, request);
				EnterCriticalSection(&lock);
				/* The list may be another one by now. */
				return 0;
			}
			--one->left;
			one->due = now + one->period;
			sendto(asking, (const char *)one->bytes, (int)one->size, 0, (const SOCKADDR *)&one->to, sizeof one->to);
		}
		next = min(next, one->due);
		at = &one->next;
	}
	return next == ~0ULL ? INFINITE : (DWORD)min(next - now, MAXLONG);
}

static DWORD WINAPI watch_network(LPVOID buffer)
{
	for (;;) {
		DWORD wait;
		EnterCriticalSection(&lock);
		if (asking != INVALID_SOCKET)
			while (hear(asking, buffer))
				;
		for (UINT at = 0; at < object_room; ++at)
			while (objects[at] && objects[at]->kind == OBJECT_ENTITY && objects[at]->entity.listening != INVALID_SOCKET &&
				hear(objects[at]->entity.listening, buffer))
				;
		wait = repeat_questions();
		LeaveCriticalSection(&lock);
		WaitForSingleObject(network_event, wait);
	}
	return 0;
}

/* A socket whose datagrams wake the thread above, which is made with the first one and stays, and the library with it. */
static SOCKET open_socket(const SOCKADDR_IN *at)
{
	static BOOL watching;
	SOCKET made;
	if (!watching) {
		HMODULE self;
		HANDLE thread;
		LPVOID const buffer = SnmpUtilMemAlloc(LONGEST_MESSAGE);
		if (!network_event)
			network_event = CreateEventW(NULL, FALSE, FALSE, NULL);
		if (!buffer || !network_event || !(thread = CreateThread(NULL, 0, watch_network, buffer, 0, NULL))) {
			SnmpUtilMemFree(buffer);
			return INVALID_SOCKET;
		}
		CloseHandle(thread);
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)&lock, &self);
		watching = TRUE;
	}
	if ((made = socket(AF_INET, SOCK_DGRAM, 0)) == INVALID_SOCKET)
		return made;
	if (bind(made, (const SOCKADDR *)at, sizeof *at) || WSAEventSelect(made, network_event, FD_READ)) {
		const int error = WSAGetLastError();
		closesocket(made);
		WSASetLastError(error);
		return INVALID_SOCKET;
	}
	return made;
}

/* ---- Sessions ---- */

EXPORT HSNMP_SESSION WINAPI SnmpCreateSession(HWND window, UINT message, SNMPAPI_CALLBACK heard, LPVOID data)
{
	HANDLE handle = NULL;
	object *session;
	EnterCriticalSection(&lock);
	if (!started)
		fail(NULL, SNMPAPI_NOT_INITIALIZED);
	else if (!heard && (!IsWindow(window) || !message))
		fail(NULL, SNMPAPI_HWND_INVALID);
	else if ((session = make(NULL, OBJECT_SESSION))) {
		session->session_of.window = window;
		session->session_of.message = message;
		session->session_of.heard = heard;
		session->session_of.data = data;
		session->session_of.error = SNMPAPI_SUCCESS;
		session->session_of.end = &session->session_of.first;
		handle = session->handle;
	}
	LeaveCriticalSection(&lock);
	return handle;
}

EXPORT HSNMP_SESSION WINAPI SnmpOpen(HWND window, UINT message)
{
	return SnmpCreateSession(window, message, NULL, NULL);
}

EXPORT SNMPAPI_STATUS WINAPI SnmpClose(HSNMP_SESSION given)
{
	object *session;
	EnterCriticalSection(&lock);
	if ((session = found(given, OBJECT_SESSION))) {
		for (UINT at = 0; at < object_room; ++at)
			if (objects[at] && objects[at] != session && objects[at]->session == given)
				discard(objects[at]);
		discard(session);
	}
	LeaveCriticalSection(&lock);
	return session ? SNMPAPI_SUCCESS : SNMPAPI_FAILURE;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpSendMsg(HSNMP_SESSION session, HSNMP_ENTITY from, HSNMP_ENTITY given_to, HSNMP_CONTEXT with, HSNMP_PDU given)
{
	static const SOCKADDR_IN any = {.sin_family = AF_INET};
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	const object *to, *context, *pdu;
	question *one = NULL;
	(void)from;
	EnterCriticalSection(&lock);
	if (!found(session, OBJECT_SESSION))
		;
	else if (!(to = found(given_to, OBJECT_ENTITY)))
		fail(session, SNMPAPI_ENTITY_INVALID);
	else if (!(context = found(with, OBJECT_CONTEXT)))
		fail(session, SNMPAPI_CONTEXT_INVALID);
	else if (!(pdu = found(given, OBJECT_PDU)))
		fail(session, SNMPAPI_PDU_INVALID);
	else if (asking == INVALID_SOCKET && (asking = open_socket(&any)) == INVALID_SOCKET)
		fail(session, SNMPAPI_TL_RESOURCE_ERROR);
	else if (!(one = SnmpUtilMemAlloc(sizeof *one)))
		fail(session, SNMPAPI_ALLOC_ERROR);
	else {
		/* Nobody answers an answer, nor what is only told. */
		const BOOL answered = pdu->pdu.kind != SNMP_PDU_RESPONSE && pdu->pdu.kind != SNMP_PDU_TRAP;
		const BOOL told = pdu->pdu.kind == SNMP_PDU_TRAP || pdu->pdu.kind == SNMP_PDU_INFORM;
		one->session = session;
		one->number = answered ? next_number() : pdu->pdu.request;
		one->request = pdu->pdu.request;
		one->to.sin_family = AF_INET;
		one->to.sin_addr = to->entity.address;
		one->to.sin_port = htons(to->entity.port ? to->entity.port : told ? NOTICE_PORT : AGENT_PORT);
		one->left = repeating == SNMPAPI_ON ? to->entity.retries : 0;
		one->period = to->entity.timeout > MAXLONG / 10 ? MAXLONG : to->entity.timeout * 10;
		one->due = GetTickCount64() + one->period;
		if (!(one->bytes = bytes_of(context, pdu, one->number, &one->size)))
			fail(session, SNMPAPI_PDU_INVALID);
		else if (sendto(asking, (const char *)one->bytes, (int)one->size, 0, (const SOCKADDR *)&one->to, sizeof one->to) == SOCKET_ERROR)
			fail(session, SNMPAPI_TL_UNDELIVERABLE);
		else {
			done = SNMPAPI_SUCCESS;
			if (answered) {
				one->next = questions;
				questions = one;
				one = NULL;
				SetEvent(network_event);
			}
		}
		if (one)
			SnmpUtilMemFree(one->bytes);
	}
	SnmpUtilMemFree(one);
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpRecvMsg(HSNMP_SESSION given, LPHSNMP_ENTITY from, LPHSNMP_ENTITY to, LPHSNMP_CONTEXT with, LPHSNMP_PDU pdu)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	object *session, *entity;
	arrival *one;
	EnterCriticalSection(&lock);
	if ((session = found(given, OBJECT_SESSION))) {
		if (!(one = session->session_of.first))
			fail(given, SNMPAPI_NOOP);
		else {
			if (!(session->session_of.first = one->next))
				session->session_of.end = &session->session_of.first;
			if (give_message(given, &one->message, with, pdu)) {
				done = SNMPAPI_SUCCESS;
				if (to)
					*to = NULL;
				if (from) {
					*from = NULL;
					if ((entity = make(given, OBJECT_ENTITY))) {
						entity->entity.address = one->from.sin_addr;
						entity->entity.port = ntohs(one->from.sin_port);
						entity->entity.timeout = USUAL_TIMEOUT;
						entity->entity.retries = USUAL_RETRIES;
						entity->entity.listening = INVALID_SOCKET;
						*from = entity->handle;
					}
				}
			}
			free_arrival(one);
		}
	}
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpCancelMsg(HSNMP_SESSION session, smiINT32 request)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	EnterCriticalSection(&lock);
	if (found(session, OBJECT_SESSION)) {
		question **at = &questions;
		while (*at && ((*at)->session != session || (*at)->request != request))
			at = &(*at)->next;
		if (*at) {
			question *const one = *at;
			*at = one->next;
			SnmpUtilMemFree(one->bytes);
			SnmpUtilMemFree(one);
			done = SNMPAPI_SUCCESS;
		} else
			fail(session, SNMPAPI_PDU_INVALID);
	}
	LeaveCriticalSection(&lock);
	return done;
}

/* Windows tells every session what arrives, whatever it asked for here. */
EXPORT SNMPAPI_STATUS WINAPI SnmpRegister(HSNMP_SESSION session, HSNMP_ENTITY from, HSNMP_ENTITY to, HSNMP_CONTEXT with, smiLPCOID notice, smiUINT32 state)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	(void)notice, (void)state;
	EnterCriticalSection(&lock);
	if (found(session, OBJECT_SESSION)) {
		if ((from && !found(from, OBJECT_ENTITY)) || (to && !found(to, OBJECT_ENTITY)))
			fail(session, SNMPAPI_ENTITY_INVALID);
		else if (with && !found(with, OBJECT_CONTEXT))
			fail(session, SNMPAPI_CONTEXT_INVALID);
		else
			done = SNMPAPI_SUCCESS;
	}
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpListenEx(HSNMP_ENTITY given, SNMPAPI_STATUS state, smiUINT32 where)
{
	SNMPAPI_STATUS done = SNMPAPI_FAILURE;
	object *entity;
	EnterCriticalSection(&lock);
	if ((entity = found(given, OBJECT_ENTITY))) {
		if (state > SNMPAPI_ON || where > SNMPLISTEN_ALL_ADDR)
			fail(entity->session, SNMPAPI_MODE_INVALID);
		else if (state == SNMPAPI_ON) {
			SOCKADDR_IN here = {.sin_family = AF_INET, .sin_port = htons(entity->entity.port ? entity->entity.port : NOTICE_PORT)};
			if (where == SNMPLISTEN_USEENTITY_ADDR)
				here.sin_addr = entity->entity.address;
			if (entity->entity.listening != INVALID_SOCKET || (entity->entity.listening = open_socket(&here)) != INVALID_SOCKET)
				done = SNMPAPI_SUCCESS;
			else
				fail(entity->session, WSAGetLastError() == WSAEADDRINUSE ? SNMPAPI_TL_IN_USE : SNMPAPI_TL_OTHER);
		} else {
			if (entity->entity.listening != INVALID_SOCKET)
				closesocket(entity->entity.listening);
			entity->entity.listening = INVALID_SOCKET;
			done = SNMPAPI_SUCCESS;
		}
	}
	LeaveCriticalSection(&lock);
	return done;
}

EXPORT SNMPAPI_STATUS WINAPI SnmpListen(HSNMP_ENTITY entity, SNMPAPI_STATUS state)
{
	return SnmpListenEx(entity, state, SNMPLISTEN_USEENTITY_ADDR);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(module);
		InitializeCriticalSection(&lock);
	}
	return TRUE;
}
