/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "input_private.h"

#define ATTRIBUTE_INPUT 0
#define ATTRIBUTE_TARGET_CONVERTED 1
#define ATTRIBUTE_CONVERTED 2
#define NO_DATA (-1)
#define GENERAL_ERROR (-2)

composed_text *open_text(context *self) { return ImmLockIMCC(self->open.text); }

void close_text(context *self) { ImmUnlockIMCC(self->open.text); }

/* The bounds of the clauses: the part the cursor covers is one of its own. */
static DWORD find_clauses(DWORD *out, DWORD length, DWORD begin, DWORD end)
{
	DWORD count = 0;
	out[count++] = 0;
	if (begin && begin < length)
		out[count++] = begin;
	if (end > begin && end < length)
		out[count++] = end;
	if (length)
		out[count++] = length;
	return count * sizeof *out;
}

BOOL set_text(context *self, const WCHAR *result, DWORD result_length, const WCHAR *text, DWORD length, LONG begin, LONG end)
{
	const BOOL marked = begin >= 0 && end > begin && (DWORD)end <= length;
	const DWORD at = begin < 0 || (DWORD)begin > length ? length : (DWORD)begin;
	/* The clauses first, which are aligned, then the texts and the attributes. */
	const DWORD size = sizeof(composed_text) + 6 * sizeof(DWORD) + (result_length + 1 + length + 1) * sizeof(WCHAR) + length;
	const HIMCC grown = ImmReSizeIMCC(self->open.text, size);
	composed_text *made;
	BYTE *base;
	DWORD index;
	if (!grown)
		return FALSE;
	self->open.text = grown;
	made = open_text(self);
	base = (BYTE *)made;
	ZeroMemory(made, size);
	made->size = size;
	made->clauses = sizeof *made;
	made->clauses_length = length ? find_clauses((DWORD *)(base + made->clauses), length, marked ? begin : 0, marked ? end : 0) : 0;
	made->result_clauses = made->clauses + 4 * sizeof(DWORD);
	made->result_clauses_length = result_length ? find_clauses((DWORD *)(base + made->result_clauses), result_length, 0, 0) : 0;
	made->text = made->result_clauses + 2 * sizeof(DWORD);
	made->text_length = length;
	CopyMemory(base + made->text, text, length * sizeof(WCHAR));
	made->result = made->text + (length + 1) * sizeof(WCHAR);
	made->result_length = result_length;
	CopyMemory(base + made->result, result, result_length * sizeof(WCHAR));
	made->attributes = made->result + (result_length + 1) * sizeof(WCHAR);
	made->attributes_length = length;
	for (index = 0; index < length; ++index)
		base[made->attributes + index] = !marked ? ATTRIBUTE_INPUT :
			index >= (DWORD)begin && index < (DWORD)end ? ATTRIBUTE_TARGET_CONVERTED : ATTRIBUTE_CONVERTED;
	made->cursor = at;
	close_text(self);
	return TRUE;
}
