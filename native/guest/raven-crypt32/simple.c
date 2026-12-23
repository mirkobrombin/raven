/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

static struct message *read_whole(DWORD encoding, DWORD flags, DWORD type, const BYTE *data, DWORD size)
{
	struct message *message = CryptMsgOpenToDecode(encoding, flags, type, 0, NULL, NULL);

	if (message && !CryptMsgUpdate(message, data, size, TRUE)) {
		CryptMsgClose(message);
		return NULL;
	}
	return message;
}

static BOOL feed(struct message *message, DWORD count, const BYTE *const *parts, const DWORD *sizes)
{
	DWORD at;

	for (at = 0; at < count; ++at)
		if (!CryptMsgUpdate(message, parts[at], sizes[at], at + 1 == count))
			return FALSE;
	return count || CryptMsgUpdate(message, NULL, 0, TRUE);
}

/* Several parts of content that is not detached, as one: a message takes its content in one piece. */
static BOOL feed_joined(struct message *message, DWORD count, const BYTE *const *parts, const DWORD *sizes)
{
	struct buffer whole = {0};
	BOOL done;
	DWORD at;

	for (at = 0; at < count; ++at)
		buffer_put(&whole, parts[at], sizes[at]);
	done = !whole.failed && CryptMsgUpdate(message, whole.data, whole.size, TRUE);
	buffer_free(&whole);
	return done;
}
