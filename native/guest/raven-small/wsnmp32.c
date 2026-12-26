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
