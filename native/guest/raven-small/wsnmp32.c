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
