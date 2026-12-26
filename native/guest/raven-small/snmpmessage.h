/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Messages of the management protocol as RFC 1157 lays them out in bytes. */
#ifndef RAVEN_SNMPMESSAGE_H
#define RAVEN_SNMPMESSAGE_H

#include "snmpvalues.h"

enum { SNMP_VERSION_ONE = 0, SNMP_GET = 0xa0, SNMP_GET_NEXT, SNMP_ANSWER, SNMP_SET, SNMP_TRAP_ONE };

typedef struct {
	LONG version;
	AsnOctetString community;
	BYTE kind;
	/* Of everything but a trap. */
	LONG request, status, index;
	/* Of a trap. */
	AsnObjectIdentifier enterprise;
	BYTE agent[4];
	LONG generic, specific;
	DWORD time;
	SnmpVarBindList bindings;
} snmp_message;

/* Writes a message at the end of a buffer and tells where it starts, or returns NULL when it doesn't fit or holds a value of no known kind. */
BYTE *write_snmp_message(const snmp_message *message, BYTE *buffer, UINT size, UINT *used);
/* The parts read are freed with free_snmp_message, also after a failure. */
BOOL read_snmp_message(const BYTE *bytes, UINT size, snmp_message *message);
void free_snmp_message(snmp_message *message);

#endif
