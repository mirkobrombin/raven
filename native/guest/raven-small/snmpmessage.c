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
