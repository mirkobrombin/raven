/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <windows.h>
#include <string.h>
#include "snmpmessage.h"

__declspec(dllimport) LPVOID WINAPI SnmpUtilMemAlloc(UINT size);
__declspec(dllimport) LPVOID WINAPI SnmpUtilMemReAlloc(LPVOID memory, UINT size);
__declspec(dllimport) VOID WINAPI SnmpUtilOidFree(AsnObjectIdentifier *name);
__declspec(dllimport) VOID WINAPI SnmpUtilMemFree(LPVOID memory);
__declspec(dllimport) VOID WINAPI SnmpUtilVarBindListFree(SnmpVarBindList *list);

/* Values that later versions of the protocol added: an address of another kind, a counter of 64 bits, and why a name has no value. */
enum { TAG_NETWORK_ADDRESS = 0x45, TAG_COUNTER64, TAG_UNSIGNED, TAG_NO_OBJECT = 0x80, TAG_NO_INSTANCE, TAG_END_OF_VIEW };

/* ---- Writing, from the end to the start, so that every size is known when its turn comes ---- */

typedef struct {
	BYTE *start, *at;
	BOOL failed;
} writer;

static void put(writer *out, BYTE byte)
{
	if (out->at == out->start)
		out->failed = TRUE;
	else
		*--out->at = byte;
}

static void put_bytes(writer *out, const BYTE *bytes, UINT count)
{
	while (count)
		put(out, bytes[--count]);
}

/* The tag and the size of what was written since `end`. */
static void close_value(writer *out, BYTE tag, const BYTE *end)
{
	const UINT size = (UINT)(end - out->at);
	UINT left = size;
	BYTE count = 0;
	if (size < 0x80)
		put(out, (BYTE)size);
	else {
		for (; left; left >>= 8, ++count)
			put(out, (BYTE)left);
		put(out, 0x80 | count);
	}
	put(out, tag);
}

/* The fewest bytes that keep the sign. */
static void put_number(writer *out, BYTE tag, LONGLONG number)
{
	const BYTE *const end = out->at;
	BYTE last;
	do {
		last = (BYTE)number;
		put(out, last);
		number >>= 8;
	} while (!(number == 0 && last < 0x80) && !(number == -1 && last >= 0x80));
	close_value(out, tag, end);
}

/* A counter of 64 bits has no sign, so its highest bit asks for one byte more. */
static void put_counter64(writer *out, ULONGLONG number)
{
	const BYTE *const end = out->at;
	BYTE last;
	do {
		last = (BYTE)number;
		put(out, last);
		number >>= 8;
	} while (number);
	if (last >= 0x80)
		put(out, 0);
	close_value(out, TAG_COUNTER64, end);
}

static void put_name(writer *out, const AsnObjectIdentifier *name)
{
	const BYTE *const end = out->at;
	/* The first two numbers share one, which every name needs. */
	if (name->idLength < 2 || name->ids[0] > 2) {
		out->failed = TRUE;
		return;
	}
	for (UINT at = name->idLength - 1; at; --at) {
		UINT number = at == 1 ? name->ids[0] * 40 + name->ids[1] : name->ids[at];
		put(out, number & 0x7f);
		while (number >>= 7)
			put(out, 0x80 | (number & 0x7f));
	}
	close_value(out, ASN_OBJECTIDENTIFIER, end);
}

static void put_value(writer *out, const AsnAny *value)
{
	const BYTE *const end = out->at;
	switch (value->asnType) {
	case ASN_INTEGER:
		put_number(out, value->asnType, value->asnValue.number);
		break;
	case ASN_COUNTER32: case ASN_GAUGE32: case ASN_TIMETICKS: case TAG_UNSIGNED:
		put_number(out, value->asnType, value->asnValue.gauge);
		break;
	case TAG_COUNTER64:
		put_counter64(out, value->asnValue.counter64.QuadPart);
		break;
	case ASN_OBJECTIDENTIFIER:
		put_name(out, &value->asnValue.object);
		break;
	case ASN_OCTETSTRING: case ASN_BITS: case ASN_IPADDRESS: case ASN_OPAQUE: case TAG_NETWORK_ADDRESS:
		put_bytes(out, value->asnValue.string.stream, value->asnValue.string.length);
		close_value(out, value->asnType, end);
		break;
	case ASN_NULL: case TAG_NO_OBJECT: case TAG_NO_INSTANCE: case TAG_END_OF_VIEW:
		close_value(out, value->asnType, end);
		break;
	default:
		out->failed = TRUE;
	}
}

BYTE *write_snmp_message(const snmp_message *message, BYTE *buffer, UINT size, UINT *used)
{
	const BYTE *const end = buffer + size;
	writer out = {buffer, buffer + size, FALSE};
	for (UINT at = message->bindings.len; at; --at) {
		const SnmpVarBind *const binding = &message->bindings.list[at - 1];
		const BYTE *const binding_end = out.at;
		put_value(&out, &binding->value);
		put_name(&out, &binding->name);
		close_value(&out, ASN_SEQUENCE, binding_end);
	}
	close_value(&out, ASN_SEQUENCE, end);
	if (message->kind == SNMP_TRAP_ONE) {
		const BYTE *agent_end;
		put_number(&out, ASN_TIMETICKS, message->time);
		put_number(&out, ASN_INTEGER, message->specific);
		put_number(&out, ASN_INTEGER, message->generic);
		agent_end = out.at;
		put_bytes(&out, message->agent, sizeof message->agent);
		close_value(&out, ASN_IPADDRESS, agent_end);
		put_name(&out, &message->enterprise);
	} else {
		put_number(&out, ASN_INTEGER, message->index);
		put_number(&out, ASN_INTEGER, message->status);
		put_number(&out, ASN_INTEGER, message->request);
	}
	close_value(&out, message->kind, end);
	{
		const BYTE *const community_end = out.at;
		put_bytes(&out, message->community.stream, message->community.length);
		close_value(&out, ASN_OCTETSTRING, community_end);
	}
	put_number(&out, ASN_INTEGER, message->version);
	close_value(&out, ASN_SEQUENCE, end);
	*used = (UINT)(end - out.at);
	return out.failed ? NULL : out.at;
}

/* ---- Reading; what comes from the network is never taken at its word ---- */

typedef struct {
	const BYTE *at, *end;
} reader;

static BOOL take(reader *from, BYTE *tag, reader *content)
{
	UINT size;
	if (from->end - from->at < 2)
		return FALSE;
	*tag = *from->at++;
	size = *from->at++;
	if (size >= 0x80) {
		UINT count = size & 0x7f;
		if (!count || count > 4 || (UINT)(from->end - from->at) < count)
			return FALSE;
		for (size = 0; count; --count)
			size = size << 8 | *from->at++;
	}
	if (size > (UINT)(from->end - from->at))
		return FALSE;
	content->at = from->at;
	content->end = from->at += size;
	return TRUE;
}

static BOOL take_as(reader *from, BYTE tag, reader *content)
{
	BYTE found;
	return take(from, &found, content) && found == tag;
}

static BOOL number_of(const reader *content, ULONGLONG *number)
{
	const UINT size = (UINT)(content->end - content->at);
	if (!size || size > 9 || (size == 9 && *content->at))
		return FALSE;
	*number = *content->at & 0x80 ? ~0ULL : 0;
	for (const BYTE *at = content->at; at < content->end; ++at)
		*number = *number << 8 | *at;
	return TRUE;
}

static BOOL take_number(reader *from, BYTE tag, LONG *number)
{
	reader content;
	ULONGLONG value;
	if (!take_as(from, tag, &content) || !number_of(&content, &value))
		return FALSE;
	*number = (LONG)value;
	return TRUE;
}

static BOOL name_of(const reader *content, AsnObjectIdentifier *name)
{
	const UINT size = (UINT)(content->end - content->at);
	UINT number = 0, count = 0;
	if (!size || size >= SNMP_MAX_OID_LEN * 5 || content->end[-1] & 0x80 || !(name->ids = SnmpUtilMemAlloc((size + 1) * sizeof *name->ids)))
		return FALSE;
	for (const BYTE *at = content->at; at < content->end; ++at) {
		number = number << 7 | (*at & 0x7f);
		if (*at & 0x80)
			continue;
		if (!count) {
			name->ids[count++] = number < 80 ? number / 40 : 2;
			number -= name->ids[0] * 40;
		}
		name->ids[count++] = number;
		number = 0;
	}
	name->idLength = count;
	return count <= SNMP_MAX_OID_LEN;
}

static BOOL text_of(const reader *content, AsnOctetString *text)
{
	const UINT size = (UINT)(content->end - content->at);
	text->stream = NULL;
	text->length = 0;
	text->dynamic = FALSE;
	if (!size)
		return TRUE;
	if (!(text->stream = SnmpUtilMemAlloc(size)))
		return FALSE;
	CopyMemory(text->stream, content->at, size);
	text->length = size;
	text->dynamic = TRUE;
	return TRUE;
}

static BOOL take_value(reader *from, AsnAny *value)
{
	reader content;
	ULONGLONG number;
	BYTE tag;
	if (!take(from, &tag, &content))
		return FALSE;
	switch (tag) {
	case ASN_INTEGER: case ASN_COUNTER32: case ASN_GAUGE32: case ASN_TIMETICKS: case TAG_COUNTER64: case TAG_UNSIGNED:
		if (!number_of(&content, &number))
			return FALSE;
		if (tag == TAG_COUNTER64)
			value->asnValue.counter64.QuadPart = number;
		else
			value->asnValue.gauge = (ULONG)number;
		break;
	case ASN_OBJECTIDENTIFIER:
		/* The kind is set first, so that a name read in part is freed with its value. */
		value->asnType = tag;
		return name_of(&content, &value->asnValue.object);
	case ASN_OCTETSTRING: case ASN_BITS: case ASN_IPADDRESS: case ASN_OPAQUE: case TAG_NETWORK_ADDRESS:
		if (!text_of(&content, &value->asnValue.string))
			return FALSE;
		break;
	case ASN_NULL: case TAG_NO_OBJECT: case TAG_NO_INSTANCE: case TAG_END_OF_VIEW:
		break;
	default:
		return FALSE;
	}
	value->asnType = tag;
	return TRUE;
}

static BOOL take_bindings(reader *from, SnmpVarBindList *list)
{
	reader all, one, name;
	UINT room = 0;
	if (!take_as(from, ASN_SEQUENCE, &all))
		return FALSE;
	while (all.at < all.end) {
		SnmpVarBind *binding;
		if (list->len == room) {
			SnmpVarBind *const grown = SnmpUtilMemReAlloc(list->list, (room = room ? room * 2 : 8) * sizeof *grown);
			if (!grown)
				return FALSE;
			list->list = grown;
		}
		binding = &list->list[list->len++];
		ZeroMemory(binding, sizeof *binding);
		binding->value.asnType = ASN_NULL;
		if (!take_as(&all, ASN_SEQUENCE, &one) || !take_as(&one, ASN_OBJECTIDENTIFIER, &name) || !name_of(&name, &binding->name) ||
			!take_value(&one, &binding->value))
			return FALSE;
	}
	return TRUE;
}

BOOL read_snmp_message(const BYTE *bytes, UINT size, snmp_message *message)
{
	reader whole = {bytes, bytes + size}, all, body, part;
	ZeroMemory(message, sizeof *message);
	if (!take_as(&whole, ASN_SEQUENCE, &all) || !take_number(&all, ASN_INTEGER, &message->version) || !take_as(&all, ASN_OCTETSTRING, &part) ||
		!text_of(&part, &message->community) || !take(&all, &message->kind, &body))
		return FALSE;
	if (message->kind != SNMP_TRAP_ONE)
		return take_number(&body, ASN_INTEGER, &message->request) && take_number(&body, ASN_INTEGER, &message->status) &&
			take_number(&body, ASN_INTEGER, &message->index) && take_bindings(&body, &message->bindings);
	if (!take_as(&body, ASN_OBJECTIDENTIFIER, &part) || !name_of(&part, &message->enterprise) || !take_as(&body, ASN_IPADDRESS, &part) ||
		part.end - part.at != sizeof message->agent)
		return FALSE;
	CopyMemory(message->agent, part.at, sizeof message->agent);
	return take_number(&body, ASN_INTEGER, &message->generic) && take_number(&body, ASN_INTEGER, &message->specific) &&
		take_number(&body, ASN_TIMETICKS, (LONG *)&message->time) && take_bindings(&body, &message->bindings);
}

void free_snmp_message(snmp_message *message)
{
	if (message->community.dynamic)
		SnmpUtilMemFree(message->community.stream);
	ZeroMemory(&message->community, sizeof message->community);
	SnmpUtilOidFree(&message->enterprise);
	SnmpUtilVarBindListFree(&message->bindings);
}
