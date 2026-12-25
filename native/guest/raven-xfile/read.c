/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Reading of DirectX files: the text form, the one made of tokens, and both compressed. */
#include "xfile.h"

#include <stdlib.h>

struct x_block {
	struct x_block *next;
	__attribute__((aligned(16))) BYTE data[];
};

enum { DEEPEST = 200 };

/* ---- the file ---- */

void *x_alloc(x_file *file, size_t size)
{
	struct x_block *const block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *block + size);
	if (!block)
		return NULL;
	block->next = file->blocks;
	file->blocks = block;
	return block->data;
}

/* The old array stays with the file: its sizes double, so all of them together are no more than the last one. */
static void *widened(x_file *file, void *old, UINT count, UINT *room, size_t size)
{
	if (count < *room)
		return old;
	const UINT wanted = *room ? *room * 2 : 8;
	void *const more = x_alloc(file, wanted * size);
	if (!more)
		return NULL;
	if (count)
		memcpy(more, old, count * size);
	*room = wanted;
	return more;
}

char *x_copy_text(x_file *file, const char *text, size_t length)
{
	char *const out = x_alloc(file, length + 1);
	if (out)
		memcpy(out, text, length);
	return out;
}

x_file *x_create(void)
{
	x_file *const file = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *file);
	if (file)
		file->references = 1;
	return file;
}

void x_add(x_file *file)
{
	InterlockedIncrement(&file->references);
}

void x_release(x_file *file)
{
	if (!file || InterlockedDecrement(&file->references))
		return;
	for (struct x_block *block = file->blocks, *next; block; block = next) {
		next = block->next;
		HeapFree(GetProcessHeap(), 0, block);
	}
	HeapFree(GetProcessHeap(), 0, file);
}

/* ---- templates ---- */

const x_template *x_template_by_id(const x_file *file, const GUID *id)
{
	for (UINT index = file->template_count; index--;)
		if (IsEqualGUID(&file->templates[index]->id, id))
			return file->templates[index];
	return NULL;
}

const x_template *x_template_by_name(const x_file *file, const char *name)
{
	for (UINT index = file->template_count; index--;)
		if (!lstrcmpiA(file->templates[index]->name, name))
			return file->templates[index];
	return NULL;
}

/* A template given again is the same one: the first stays, and so do the objects that use it. */
static x_result keep_template(x_file *file, x_template *own)
{
	const x_template *const old = x_template_by_id(file, &own->id);
	if (old && !lstrcmpiA(old->name, own->name) && old->count == own->count)
		return X_FINE;
	x_template **const list = widened(file, file->templates, file->template_count, &file->template_room, sizeof *list);
	if (!list)
		return X_NO_MEMORY;
	file->templates = list;
	list[file->template_count++] = own;
	return X_FINE;
}

x_result x_copy_templates(x_file *to, const x_file *from)
{
	x_result result = X_FINE;
	for (UINT index = 0; result == X_FINE && index < from->template_count; ++index) {
		const x_template *const old = from->templates[index];
		x_template *const own = x_alloc(to, sizeof *own);
		if (!own)
			return X_NO_MEMORY;
		*own = *old;
		own->name = x_copy_text(to, old->name, strlen(old->name));
		own->members = x_alloc(to, old->count * sizeof *own->members);
		own->allowed = x_alloc(to, old->allowed_count * sizeof *own->allowed);
		own->allowed_ids = x_alloc(to, old->allowed_count * sizeof *own->allowed_ids);
		if (!own->name || !own->members || !own->allowed || !own->allowed_ids)
			return X_NO_MEMORY;
		for (UINT at = 0; at < old->count; ++at) {
			own->members[at] = old->members[at];
			own->members[at].name = x_copy_text(to, old->members[at].name, strlen(old->members[at].name));
			/* A template uses only ones from before it, which are here already. */
			if (old->members[at].of && !(own->members[at].of = x_template_by_name(to, old->members[at].of->name)))
				return X_NO_TEMPLATE;
			if (!own->members[at].name)
				return X_NO_MEMORY;
		}
		for (UINT at = 0; at < old->allowed_count; ++at) {
			own->allowed[at] = x_copy_text(to, old->allowed[at], strlen(old->allowed[at]));
			own->allowed_ids[at] = old->allowed_ids[at];
			if (!own->allowed[at])
				return X_NO_MEMORY;
		}
		result = keep_template(to, own);
	}
	return result;
}

/* ---- tokens ---- */

typedef enum { T_END, T_NAME, T_TEXT, T_NUMBER, T_GUID, T_OPEN, T_CLOSE, T_BRACKET, T_BRACKET_END, T_DOT, T_COMMA, T_SEMICOLON, T_OTHER } token_kind;

typedef struct {
	x_file *file;
	const BYTE *at, *end;
	BOOL binary, wide;
	UINT listed;                /* numbers left of a list of a file of tokens */
	BOOL floats;                /* they have a point */
	BOOL kept;                  /* the last token is to be read once more */
	int depth;
	token_kind kind;
	const char *text;
	size_t length;
	double number;
	DWORD whole;
	GUID id;
} reader;

static BOOL take(reader *in, void *out, size_t size)
{
	if ((size_t)(in->end - in->at) < size)
		return FALSE;
	memcpy(out, in->at, size);
	in->at += size;
	return TRUE;
}

static BOOL take_text(reader *in)
{
	DWORD length;
	if (!take(in, &length, 4) || length > (size_t)(in->end - in->at))
		return FALSE;
	in->text = (const char *)in->at;
	in->length = length;
	in->at += length;
	return TRUE;
}

static token_kind token_of(reader *in)
{
	static const char *const words[] = {"WORD", "DWORD", "FLOAT", "DOUBLE", "CHAR", "UCHAR", "SWORD", "SDWORD", "VOID", "LPSTR", "UNICODE", "CSTRING", "array"};
	WORD token;
	float single;
	DWORD count;
	if (in->listed) {
		--in->listed;
		if (!in->floats) {
			if (!take(in, &in->whole, 4))
				return T_END;
			in->number = in->whole;
			return T_NUMBER;
		}
		if (in->wide ? !take(in, &in->number, 8) : !take(in, &single, 4))
			return T_END;
		if (!in->wide)
			in->number = single;
		in->whole = in->number >= 0 && in->number < 4294967296.0 ? (DWORD)in->number : 0;
		return T_NUMBER;
	}
	if (!take(in, &token, 2))
		return T_END;
	switch (token) {
	case 1: return take_text(in) ? T_NAME : T_OTHER;
	case 2: return take_text(in) ? T_TEXT : T_OTHER;
	case 3:
		in->listed = 1;
		in->floats = FALSE;
		return token_of(in);
	case 5: return take(in, &in->id, 16) ? T_GUID : T_OTHER;
	case 6:
	case 7:
		if (!take(in, &count, 4))
			return T_OTHER;
		in->listed = count;
		in->floats = token == 7;
		return token_of(in);
	case 10: return T_OPEN;
	case 11: return T_CLOSE;
	case 14: return T_BRACKET;
	case 15: return T_BRACKET_END;
	case 18: return T_DOT;
	case 19: return T_COMMA;
	case 20: return T_SEMICOLON;
	case 31:
		in->text = "template";
		in->length = 8;
		return T_NAME;
	}
	if (token < 40 || token - 40u >= ARRAYSIZE(words))
		return T_OTHER;
	in->text = words[token - 40];
	in->length = strlen(in->text);
	return T_NAME;
}

static BOOL read_guid(const char *text, size_t length, GUID *out)
{
	BYTE digits[32];
	UINT count = 0;
	for (size_t at = 0; at < length; ++at) {
		const char c = text[at];
		if (c == '-' || c == ' ' || c == '\t')
			continue;
		const int value = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
		if (value < 0 || count == 32)
			return FALSE;
		digits[count++] = (BYTE)value;
	}
	if (count != 32)
		return FALSE;
	BYTE bytes[16];
	for (UINT index = 0; index < 16; ++index)
		bytes[index] = (BYTE)(digits[index * 2] << 4 | digits[index * 2 + 1]);
	out->Data1 = (DWORD)bytes[0] << 24 | (DWORD)bytes[1] << 16 | (DWORD)bytes[2] << 8 | bytes[3];
	out->Data2 = (WORD)(bytes[4] << 8 | bytes[5]);
	out->Data3 = (WORD)(bytes[6] << 8 | bytes[7]);
	memcpy(out->Data4, bytes + 8, 8);
	return TRUE;
}
