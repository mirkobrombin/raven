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

/* What the word is: a number, also one that is none ("1.#QNAN0"), or else a name. */
static token_kind word_kind(reader *in)
{
	char word[64], *end;
	const char first = *in->text;
	if (!((first >= '0' && first <= '9') || first == '-' || first == '+' || first == '.') || in->length >= sizeof word)
		return T_NAME;
	memcpy(word, in->text, in->length);
	word[in->length] = 0;
	in->number = strtod(word, &end);
	if (*end == '#')
		in->number = 0;
	else if (*end || end == word)
		return T_NAME;
	in->whole = strchr(word, '.') || strchr(word, 'e') || strchr(word, 'E') ? (DWORD)(LONGLONG)in->number : first == '-' ? (DWORD)strtol(word, NULL, 10) :
		strtoul(word, NULL, 10);
	return T_NUMBER;
}

static token_kind text_token(reader *in)
{
	for (; in->at < in->end; ++in->at) {
		const BYTE c = *in->at;
		if (c == '#' || (c == '/' && in->end - in->at > 1 && in->at[1] == '/')) {
			while (in->at + 1 < in->end && *in->at != '\n')
				++in->at;
			continue;
		}
		if (c > ' ')
			break;
	}
	if (in->at == in->end)
		return T_END;
	const BYTE c = *in->at;
	in->text = (const char *)in->at;
	if (c == '"' || c == '<') {
		const BYTE last = c == '"' ? '"' : '>';
		const BYTE *end = ++in->at;
		while (end < in->end && *end != last)
			end += *end == '\\' && c == '"' && end + 1 < in->end ? 2 : 1;
		if (end >= in->end)
			return T_OTHER;
		in->text = (const char *)in->at;
		in->length = (size_t)(end - in->at);
		in->at = end + 1;
		return c == '"' ? T_TEXT : read_guid(in->text, in->length, &in->id) ? T_GUID : T_OTHER;
	}
	switch (c) {
	case '{': ++in->at; return T_OPEN;
	case '}': ++in->at; return T_CLOSE;
	case '[': ++in->at; return T_BRACKET;
	case ']': ++in->at; return T_BRACKET_END;
	case ',': ++in->at; return T_COMMA;
	case ';': ++in->at; return T_SEMICOLON;
	}
	if (c == '.' && (in->end - in->at < 2 || in->at[1] < '0' || in->at[1] > '9')) {
		++in->at;
		return T_DOT;
	}
	while (in->at < in->end && *in->at > ' ' && !strchr("{}[],;<>\"", *in->at))
		++in->at;
	in->length = (size_t)(in->at - (const BYTE *)in->text);
	if (!in->length) {
		++in->at;
		return T_OTHER;
	}
	return word_kind(in);
}

static token_kind next(reader *in)
{
	if (in->kept)
		in->kept = FALSE;
	else
		in->kind = in->binary ? token_of(in) : text_token(in);
	return in->kind;
}

static void back(reader *in)
{
	in->kept = TRUE;
}

/* The next token that is no separator. */
static token_kind next_value(reader *in)
{
	token_kind kind;
	do
		kind = next(in);
	while (kind == T_COMMA || kind == T_SEMICOLON);
	return kind;
}

static BOOL word_is(const reader *in, const char *word)
{
	return strlen(word) == in->length && CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, in->text, (int)in->length, word, (int)in->length) == CSTR_EQUAL;
}

/* A name; in a text one may look like a number. */
static char *take_name(reader *in)
{
	return x_copy_text(in->file, in->text, in->length);
}

static BOOL is_name(const reader *in, token_kind kind)
{
	return kind == T_NAME || (kind == T_NUMBER && !in->binary);
}

/* ---- templates in a file ---- */

static x_result read_member(reader *in, x_template *own, UINT *room)
{
	static const struct {
		const char *name;
		x_type type;
	} types[] = {{"WORD", X_WORD}, {"DWORD", X_DWORD}, {"FLOAT", X_FLOAT}, {"DOUBLE", X_DOUBLE}, {"CHAR", X_CHAR}, {"UCHAR", X_UCHAR}, {"BYTE", X_UCHAR},
		{"SWORD", X_SWORD}, {"SDWORD", X_SDWORD}, {"STRING", X_STRING}, {"LPSTR", X_STRING}, {"CSTRING", X_STRING}, {"UNICODE", X_STRING}};
	x_member member = {.type = X_STRUCT};
	const BOOL array = word_is(in, "array");
	if (array && next(in) != T_NAME)
		return X_PARSE_ERROR;
	for (UINT index = 0; index < ARRAYSIZE(types); ++index)
		if (word_is(in, types[index].name))
			member.type = types[index].type;
	if (member.type == X_STRUCT) {
		char *const name = take_name(in);
		if (!name)
			return X_NO_MEMORY;
		if (!(member.of = x_template_by_name(in->file, name)))
			return X_NO_TEMPLATE;
	}
	member.name = "";
	if (is_name(in, next(in))) {
		if (!(member.name = take_name(in)))
			return X_NO_MEMORY;
		next(in);
	}
	while (in->kind == T_BRACKET) {
		if (!array || member.dimensions == X_DIMENSIONS)
			return X_BAD_ARRAY_SIZE;
		if (next(in) == T_NUMBER) {
			member.sizes[member.dimensions].value = in->whole;
		} else if (in->kind == T_NAME) {
			UINT index = 0;
			while (index < own->count && !(own->members[index].type <= X_SDWORD && !own->members[index].dimensions && word_is(in, own->members[index].name)))
				++index;
			if (index == own->count)
				return X_BAD_ARRAY_SIZE;
			member.sizes[member.dimensions].is_member = TRUE;
			member.sizes[member.dimensions].value = index;
		} else {
			return X_PARSE_ERROR;
		}
		++member.dimensions;
		if (next(in) != T_BRACKET_END)
			return X_PARSE_ERROR;
		next(in);
	}
	if (in->kind != T_SEMICOLON || (array && !member.dimensions))
		return X_PARSE_ERROR;
	x_member *const list = widened(in->file, own->members, own->count, room, sizeof *list);
	if (!list)
		return X_NO_MEMORY;
	own->members = list;
	list[own->count++] = member;
	return X_FINE;
}

static x_result read_limits(reader *in, x_template *own)
{
	UINT room = 0, id_room = 0;
	if (next(in) == T_DOT) {
		own->open = TRUE;
		while (next(in) == T_DOT)
			;
		return in->kind == T_BRACKET_END ? X_FINE : X_PARSE_ERROR;
	}
	own->restricted = TRUE;
	while (in->kind == T_NAME) {
		const char **const names = widened(in->file, own->allowed, own->allowed_count, &room, sizeof *names);
		GUID *const ids = widened(in->file, own->allowed_ids, own->allowed_count, &id_room, sizeof *ids);
		char *const name = take_name(in);
		if (!names || !ids || !name)
			return X_NO_MEMORY;
		own->allowed = names;
		own->allowed_ids = ids;
		names[own->allowed_count] = name;
		if (next(in) == T_GUID) {
			ids[own->allowed_count] = in->id;
			next(in);
		}
		++own->allowed_count;
		if (in->kind == T_COMMA)
			next(in);
	}
	return in->kind == T_BRACKET_END ? X_FINE : X_PARSE_ERROR;
}

static x_result read_template(reader *in)
{
	x_template *const own = x_alloc(in->file, sizeof *own);
	UINT room = 0;
	if (!own)
		return X_NO_MEMORY;
	if (!is_name(in, next(in)))
		return X_PARSE_ERROR;
	if (!(own->name = take_name(in)))
		return X_NO_MEMORY;
	if (next(in) != T_OPEN || next(in) != T_GUID)
		return X_PARSE_ERROR;
	own->id = in->id;
	while (next_value(in) != T_CLOSE) {
		const x_result result = in->kind == T_NAME ? read_member(in, own, &room) : in->kind == T_BRACKET ? read_limits(in, own) : X_PARSE_ERROR;
		if (result != X_FINE)
			return result;
	}
	return keep_template(in->file, own);
}

/* ---- objects ---- */

typedef struct {
	BYTE *data;
	size_t size, room;
} value_buffer;

static BOOL append(value_buffer *to, const void *value, size_t size)
{
	if (to->room - to->size < size) {
		const size_t wanted = to->room ? to->room * 2 : 256;
		BYTE *const more = to->data ? HeapReAlloc(GetProcessHeap(), 0, to->data, wanted) : HeapAlloc(GetProcessHeap(), 0, wanted);
		if (!more)
			return FALSE;
		to->data = more;
		to->room = wanted;
	}
	memcpy(to->data + to->size, value, size);
	to->size += size;
	return TRUE;
}

/* The text without the bars that stand before quotes and bars. */
static char *take_string(reader *in)
{
	char *const out = x_alloc(in->file, in->length + 1);
	size_t to = 0;
	for (size_t from = 0; out && from < in->length; ++from) {
		if (!in->binary && in->text[from] == '\\' && from + 1 < in->length && (in->text[from + 1] == '"' || in->text[from + 1] == '\\'))
			++from;
		out[to++] = in->text[from];
	}
	return out;
}

static x_result read_values(reader *in, const x_template *of, value_buffer *to);

/* Where the values of an object end too early the rest of them are nothing. */
static x_result leave_out(reader *in, const x_member *member, value_buffer *to, DWORD *whole)
{
	static const double nothing;
	const char *const text = member->type == X_STRING ? x_copy_text(in->file, "", 0) : NULL;
	*whole = 0;
	if (member->type == X_STRING)
		return text && append(to, &text, sizeof text) ? X_FINE : X_NO_MEMORY;
	return append(to, &nothing, x_type_size(member->type)) ? X_FINE : X_NO_MEMORY;
}

static x_result read_value(reader *in, const x_member *member, value_buffer *to, DWORD *whole)
{
	BOOL fits = TRUE;
	if (member->type == X_STRUCT)
		return read_values(in, member->of, to);
	next_value(in);
	if (in->kind != (member->type == X_STRING ? T_TEXT : T_NUMBER)) {
		back(in);
		if (in->kind == T_CLOSE && in->file->forgiving)
			return leave_out(in, member, to, whole);
		return in->kind == T_END ? X_BAD_FILE : X_BAD_VALUE;
	}
	*whole = in->whole;
	switch (member->type) {
	case X_WORD:
	case X_SWORD: fits = append(to, &(WORD){(WORD)in->whole}, 2); break;
	case X_DWORD:
	case X_SDWORD: fits = append(to, &in->whole, 4); break;
	case X_FLOAT: fits = append(to, &(float){(float)in->number}, 4); break;
	case X_DOUBLE: fits = append(to, &in->number, 8); break;
	case X_CHAR:
	case X_UCHAR: fits = append(to, &(BYTE){(BYTE)in->whole}, 1); break;
	case X_STRING: {
		char *const text = take_string(in);
		fits = text && append(to, &text, sizeof text);
		break;
	}
	case X_STRUCT: break;
	}
	return fits ? X_FINE : X_NO_MEMORY;
}

static x_result read_values(reader *in, const x_template *of, value_buffer *to)
{
	DWORD *const counts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (of->count + 1) * sizeof *counts);
	x_result result = counts ? X_FINE : X_NO_MEMORY;
	for (UINT index = 0; result == X_FINE && index < of->count; ++index) {
		const x_member *const member = &of->members[index];
		ULONGLONG times = 1;
		for (UINT at = 0; at < member->dimensions; ++at) {
			times *= member->sizes[at].is_member ? counts[member->sizes[at].value] : member->sizes[at].value;
			if (times > 0xffffffff)
				result = X_BAD_ARRAY_SIZE;
		}
		if (member->type == X_STRUCT && !member->of->count)
			times = 0;
		while (result == X_FINE && times--)
			result = read_value(in, member, to, &counts[index]);
	}
	HeapFree(GetProcessHeap(), 0, counts);
	return result;
}

x_result x_add_child(x_file *file, x_object *to, x_object *child)
{
	x_object **const list = widened(file, to->children, to->count, &to->room, sizeof *list);
	if (!list)
		return X_NO_MEMORY;
	to->children = list;
	list[to->count++] = child;
	return X_FINE;
}

x_result x_make_reference(x_file *file, const char *name, const GUID *id, x_object **out)
{
	x_object *const own = x_alloc(file, sizeof *own);
	if (!own || (name && !(own->name = x_copy_text(file, name, strlen(name)))))
		return X_NO_MEMORY;
	own->is_reference = TRUE;
	if (id) {
		own->id = *id;
		own->has_id = TRUE;
	}
	*out = own;
	return X_FINE;
}

static x_result read_reference(reader *in, x_object *parent)
{
	char *name = NULL;
	GUID id;
	const GUID *given = NULL;
	x_object *own;
	if (is_name(in, next_value(in))) {
		if (!(name = take_name(in)))
			return X_NO_MEMORY;
		next_value(in);
	}
	if (in->kind == T_GUID) {
		id = in->id;
		given = &id;
		next_value(in);
	}
	if (in->kind != T_CLOSE || (!name && !given))
		return X_BAD_REFERENCE;
	const x_result result = x_make_reference(in->file, name, given, &own);
	return result == X_FINE ? x_add_child(in->file, parent, own) : result;
}

/* The reader has just passed the name of the object's template. */
static x_result read_object(reader *in, x_object *parent)
{
	value_buffer values = {0};
	x_object *const own = x_alloc(in->file, sizeof *own);
	char *const type = take_name(in);
	if (!own || !type)
		return X_NO_MEMORY;
	if (!(own->of = x_template_by_name(in->file, type)))
		return X_NO_TEMPLATE;
	if (in->depth == DEEPEST)
		return X_BAD_FILE;
	if (is_name(in, next(in))) {
		if (!(own->name = take_name(in)))
			return X_NO_MEMORY;
		next(in);
	}
	if (in->kind != T_OPEN)
		return X_PARSE_ERROR;
	if (next(in) == T_GUID) {
		own->id = in->id;
		own->has_id = TRUE;
	} else {
		back(in);
	}
	x_result result = read_values(in, own->of, &values);
	if (result == X_FINE && values.size) {
		if (!(own->data = x_alloc(in->file, values.size)))
			result = X_NO_MEMORY;
		else
			memcpy(own->data, values.data, own->size = values.size);
	}
	HeapFree(GetProcessHeap(), 0, values.data);
	++in->depth;
	while (result == X_FINE && next_value(in) != T_CLOSE)
		result = in->kind == T_NAME ? read_object(in, own) : in->kind == T_OPEN ? read_reference(in, own) : in->kind == T_END ? X_BAD_FILE : X_PARSE_ERROR;
	--in->depth;
	return result == X_FINE ? x_add_child(in->file, parent, own) : result;
}

x_object *x_find(x_object *in, const char *name, const GUID *id)
{
	for (UINT index = 0; index < in->count; ++index) {
		x_object *const own = in->children[index];
		if (own->is_reference)
			continue;
		if ((!name || (own->name && !strcmp(own->name, name))) && (!id || (own->has_id && IsEqualGUID(&own->id, id))))
			return own;
		x_object *const below = x_find(own, name, id);
		if (below)
			return below;
	}
	return NULL;
}

static x_result resolve(x_object *top, x_object *in)
{
	x_result result = X_FINE;
	for (UINT index = 0; index < in->count; ++index) {
		x_object *const own = in->children[index];
		if (!own->is_reference) {
			const x_result below = resolve(top, own);
			result = result == X_FINE ? below : result;
		} else if (!(own->target = x_find(top, own->name, own->has_id ? &own->id : NULL))) {
			result = X_BAD_REFERENCE;
		}
	}
	return result;
}

/* The blocks after the header of a compressed file, joined. */
static x_result expand(x_file *file, const BYTE **data, size_t *size)
{
	DWORD whole;
	if (*size < 4)
		return X_BAD_FILE;
	memcpy(&whole, *data, 4);
	/* The size counts the header, which is not compressed. */
	if (whole < 16 || whole - 16 > *size * 1100ull)
		return X_BAD_FILE;
	BYTE *const out = x_alloc(file, whole);
	const BYTE *at = *data + 4;
	const BYTE *const end = *data + *size;
	size_t made = 0;
	if (!out)
		return X_NO_MEMORY;
	while (made < whole - 16) {
		WORD counts[2];
		if (end - at < 4)
			return X_BAD_FILE;
		memcpy(counts, at, 4);
		at += 4;
		if (counts[1] > end - at || counts[0] > whole - 16 - made || !counts[0] || !mszip_inflate(at, counts[1], out, made, made + counts[0]))
			return X_BAD_FILE;
		at += counts[1];
		made += counts[0];
	}
	*data = out;
	*size = made;
	return X_FINE;
}

x_result x_read(x_file *file, const void *data, size_t size, BOOL objects)
{
	const BYTE *from = data;
	reader in = {.file = file};
	if (size < 16 || memcmp(from, "xof ", 4))
		return X_BAD_FILE_TYPE;
	if (memcmp(from + 4, "0302", 4) && memcmp(from + 4, "0303", 4))
		return X_BAD_VERSION;
	if (memcmp(from + 12, "0032", 4) && memcmp(from + 12, "0064", 4))
		return X_BAD_FLOAT_SIZE;
	in.wide = from[13] == '0' && from[14] == '6';
	const BOOL compressed = !memcmp(from + 8, "tzip", 4) || !memcmp(from + 8, "bzip", 4);
	in.binary = from[8] == 'b';
	if (!compressed && memcmp(from + 8, "txt ", 4) && memcmp(from + 8, "bin ", 4))
		return X_BAD_FILE_TYPE;
	from += 16;
	size -= 16;
	x_result result = compressed ? expand(file, &from, &size) : X_FINE;
	in.at = from;
	in.end = from + size;
	while (result == X_FINE && next_value(&in) != T_END) {
		if (in.kind == T_NAME && word_is(&in, "template"))
			result = read_template(&in);
		else if (in.kind == T_NAME && objects)
			result = read_object(&in, &file->top);
		else
			result = X_PARSE_ERROR;
	}
	if (objects) {
		const x_result found = resolve(&file->top, &file->top);
		result = result == X_FINE ? found : result;
		file->failure = result;
	}
	return result;
}
