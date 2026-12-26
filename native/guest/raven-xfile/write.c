/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Writing of DirectX files. */
#include "xfile.h"

#include <stdio.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

typedef struct {
	BYTE *data;
	size_t size, room;
	BOOL text, failed;
	UINT indent;
	size_t list;                /* where the count of the open list of numbers lies */
	BOOL floats;
} writer;

static void put(writer *to, const void *data, size_t size)
{
	if (to->failed)
		return;
	if (to->room - to->size < size) {
		const size_t wanted = MAX(to->room * 2, to->size + size + 4096);
		BYTE *const more = to->data ? HeapReAlloc(GetProcessHeap(), 0, to->data, wanted) : HeapAlloc(GetProcessHeap(), 0, wanted);
		if (!more) {
			to->failed = TRUE;
			return;
		}
		to->data = more;
		to->room = wanted;
	}
	memcpy(to->data + to->size, data, size);
	to->size += size;
}

static void put_text(writer *to, const char *text)
{
	put(to, text, strlen(text));
}

static void put_line(writer *to)
{
	put_text(to, "\r\n");
	for (UINT index = 0; index < to->indent; ++index)
		put_text(to, " ");
}

/* Any token that is no number ends a list. */
static void put_token(writer *to, WORD token)
{
	to->list = 0;
	put(to, &token, 2);
}

static void put_name(writer *to, WORD token, const char *name)
{
	const DWORD length = (DWORD)strlen(name);
	put_token(to, token);
	put(to, &length, 4);
	put(to, name, length);
}

static void put_number(writer *to, BOOL is_float, const void *value)
{
	if (!to->list || to->floats != is_float) {
		const DWORD none = 0;
		put_token(to, is_float ? 7 : 6);
		to->list = to->size;
		to->floats = is_float;
		put(to, &none, 4);
	}
	if (to->failed)
		return;
	DWORD count;
	memcpy(&count, to->data + to->list, 4);
	++count;
	memcpy(to->data + to->list, &count, 4);
	put(to, value, 4);
}

static void put_guid(writer *to, const GUID *id)
{
	char text[48];
	if (!to->text) {
		put_token(to, 5);
		put(to, id, 16);
		return;
	}
	snprintf(text, sizeof text, "<%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x>", (unsigned long)id->Data1, id->Data2, id->Data3, id->Data4[0], id->Data4[1],
		id->Data4[2], id->Data4[3], id->Data4[4], id->Data4[5], id->Data4[6], id->Data4[7]);
	put_text(to, text);
}

static const struct {
	const char *name;
	WORD token;
	BYTE size;
} types[] = {{"WORD", 40, 2}, {"DWORD", 41, 4}, {"FLOAT", 42, 4}, {"DOUBLE", 43, 8}, {"CHAR", 44, 1}, {"UCHAR", 45, 1}, {"SWORD", 46, 2}, {"SDWORD", 47, 4},
	{"STRING", 49, sizeof(char *)}};

static void write_template(writer *to, const x_template *own)
{
	char text[32];
	if (to->text) {
		put_text(to, "template ");
		put_text(to, own->name);
		put_text(to, " {\r\n ");
	} else {
		put_token(to, 31);
		put_name(to, 1, own->name);
		put_token(to, 10);
	}
	put_guid(to, &own->id);
	for (UINT index = 0; index < own->count; ++index) {
		const x_member *const member = &own->members[index];
		const char *const type = member->type == X_STRUCT ? member->of->name : types[member->type].name;
		if (to->text) {
			put_text(to, member->dimensions ? "\r\n array " : "\r\n ");
			put_text(to, type);
			put_text(to, " ");
			put_text(to, member->name);
		} else {
			if (member->dimensions)
				put_token(to, 52);
			if (member->type == X_STRUCT)
				put_name(to, 1, type);
			else
				put_token(to, types[member->type].token);
			if (*member->name)
				put_name(to, 1, member->name);
		}
		for (UINT at = 0; at < member->dimensions; ++at) {
			const DWORD value = member->sizes[at].value;
			if (to->text) {
				put_text(to, "[");
				if (member->sizes[at].is_member)
					put_text(to, own->members[value].name);
				else
					put_text(to, (snprintf(text, sizeof text, "%lu", (unsigned long)value), text));
				put_text(to, "]");
				continue;
			}
			put_token(to, 14);
			if (member->sizes[at].is_member) {
				put_name(to, 1, own->members[value].name);
			} else {
				put_token(to, 3);
				put(to, &value, 4);
			}
			put_token(to, 15);
		}
		if (to->text)
			put_text(to, ";");
		else
			put_token(to, 20);
	}
	if (own->open || own->restricted) {
		if (to->text)
			put_text(to, "\r\n [");
		else
			put_token(to, 14);
		for (UINT index = 0; index < 3 && own->open; ++index)
			if (to->text)
				put_text(to, ".");
			else
				put_token(to, 18);
		for (UINT index = 0; index < own->allowed_count && !own->open; ++index) {
			static const GUID none;
			if (to->text) {
				put_text(to, index ? ", " : "");
				put_text(to, own->allowed[index]);
				put_text(to, " ");
			} else {
				if (index)
					put_token(to, 19);
				put_name(to, 1, own->allowed[index]);
			}
			if (!IsEqualGUID(&own->allowed_ids[index], &none))
				put_guid(to, &own->allowed_ids[index]);
		}
		if (to->text)
			put_text(to, "]");
		else
			put_token(to, 15);
	}
	if (to->text)
		put_text(to, "\r\n}\r\n\r\n");
	else
		put_token(to, 11);
}

static DWORD whole_value(x_type type, const BYTE *from)
{
	DWORD value = 0;
	memcpy(&value, from, MIN(types[type].size, 4));
	return type == X_SWORD ? (DWORD)(SHORT)value : type == X_CHAR ? (DWORD)(signed char)value : value;
}

/* How many values an array member has; counts[] are those of the members before it. */
static ULONGLONG member_times(const x_member *member, const DWORD *counts)
{
	ULONGLONG times = 1;
	for (UINT at = 0; at < member->dimensions && times <= 0xffffffff; ++at)
		times *= member->sizes[at].is_member ? counts[member->sizes[at].value] : member->sizes[at].value;
	return times > 0xffffffff ? 0xffffffff : times;
}

/* Goes over the values of a template, and stops after the member of this name, which begins at `start`. */
static size_t measure(const x_template *of, const BYTE *data, size_t left, const char *name, size_t *start)
{
	DWORD *const counts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (of->count + 1) * sizeof *counts);
	size_t size = 0;
	BOOL found = FALSE;
	for (UINT index = 0; counts && index < of->count && size <= left && !found; ++index) {
		const x_member *const member = &of->members[index];
		ULONGLONG times = member_times(member, counts);
		if (name && !strcmp(member->name, name)) {
			found = TRUE;
			*start = size;
		}
		if (member->type != X_STRUCT) {
			if (times * types[member->type].size > left - size) {
				size = left + 1;
				break;
			}
			if (times && member->type != X_STRING)
				counts[index] = whole_value(member->type, data + size);
			size += (size_t)times * types[member->type].size;
			continue;
		}
		for (; member->of->count && times && size <= left; --times)
			size += measure(member->of, data + size, left - size, NULL, NULL);
	}
	HeapFree(GetProcessHeap(), 0, counts);
	return counts && (found || !name) ? size : left + 1;
}

/* The bytes of `data` the values of a template take, or more than `left` when they do not fit. */
size_t x_template_size(const x_template *of, const BYTE *data, size_t left)
{
	return measure(of, data, left, NULL, NULL);
}

BOOL x_member_place(const x_template *of, const BYTE *data, size_t size, const char *name, size_t *start, size_t *length)
{
	size_t from = 0;
	const size_t end = measure(of, data, size, name, &from);
	*start = from;
	*length = end - from;
	return end <= size;
}

size_t x_type_size(x_type type)
{
	return types[type].size;
}

static void write_value(writer *to, x_type type, const BYTE *from)
{
	char text[400];
	if (type == X_STRING) {
		const char *string;
		memcpy(&string, from, sizeof string);
		if (!string)
			string = "";
		if (!to->text) {
			put_name(to, 2, string);
			put_token(to, 20);
			return;
		}
		put_text(to, "\"");
		for (; *string; ++string) {
			if (*string == '"' || *string == '\\')
				put_text(to, "\\");
			put(to, string, 1);
		}
		put_text(to, "\"");
		return;
	}
	if (type == X_FLOAT || type == X_DOUBLE) {
		float single;
		double wide;
		if (type == X_FLOAT) {
			memcpy(&single, from, 4);
			wide = single;
		} else {
			memcpy(&wide, from, 8);
			single = (float)wide;
		}
		if (to->text)
			put_text(to, (snprintf(text, sizeof text, "%f", wide), text));
		else
			put_number(to, TRUE, &single);
		return;
	}
	const DWORD value = whole_value(type, from);
	if (!to->text)
		put_number(to, FALSE, &value);
	else if (type == X_CHAR || type == X_SWORD || type == X_SDWORD)
		put_text(to, (snprintf(text, sizeof text, "%ld", (long)(LONG)value), text));
	else
		put_text(to, (snprintf(text, sizeof text, "%lu", (unsigned long)value), text));
}

/* Each member ends with a semicolon, and so does an array after its last value; commas stand between the values. */
static const BYTE *write_values(writer *to, const x_template *of, const BYTE *from)
{
	DWORD *const counts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (of->count + 1) * sizeof *counts);
	to->failed |= !counts;
	for (UINT index = 0; !to->failed && index < of->count; ++index) {
		const x_member *const member = &of->members[index];
		const ULONGLONG times = member_times(member, counts);
		for (ULONGLONG at = 0; at < times && !to->failed; ++at) {
			if (at && to->text)
				put_text(to, ",");
			if (at && to->text && member->type == X_STRUCT)
				put_line(to);
			if (member->type == X_STRUCT) {
				from = write_values(to, member->of, from);
				continue;
			}
			write_value(to, member->type, from);
			if (member->type != X_STRING)
				counts[index] = whole_value(member->type, from);
			from += types[member->type].size;
		}
		if (to->text)
			put_text(to, ";");
		if (to->text && member->dimensions)
			put_line(to);
	}
	HeapFree(GetProcessHeap(), 0, counts);
	return from;
}

static void write_object(writer *to, const x_object *own)
{
	if (own->is_reference) {
		if (to->text) {
			put_text(to, "{ ");
			put_text(to, own->name ? own->name : "");
			put_text(to, " ");
		} else {
			put_token(to, 10);
			if (own->name)
				put_name(to, 1, own->name);
		}
		if (own->has_id)
			put_guid(to, &own->id);
		if (to->text)
			put_text(to, " }");
		else
			put_token(to, 11);
		return;
	}
	if (to->text) {
		put_text(to, own->of->name);
		put_text(to, " ");
		if (own->name && *own->name) {
			put_text(to, own->name);
			put_text(to, " ");
		}
		put_text(to, "{");
	} else {
		put_name(to, 1, own->of->name);
		if (own->name && *own->name)
			put_name(to, 1, own->name);
		put_token(to, 10);
	}
	++to->indent;
	if (own->has_id) {
		if (to->text)
			put_line(to);
		put_guid(to, &own->id);
	}
	if (to->text)
		put_line(to);
	write_values(to, own->of, own->data);
	for (UINT index = 0; index < own->count; ++index) {
		if (to->text)
			put_line(to);
		write_object(to, own->children[index]);
	}
	--to->indent;
	if (to->text) {
		put_line(to);
		put_text(to, "}");
	} else {
		put_token(to, 11);
	}
}

static void list_template(const x_template *own, const x_template **list, UINT *count, UINT room)
{
	for (UINT index = 0; index < own->count; ++index)
		if (own->members[index].of)
			list_template(own->members[index].of, list, count, room);
	for (UINT index = 0; index < *count; ++index)
		if (list[index] == own)
			return;
	if (*count < room)
		list[(*count)++] = own;
}

void x_list_templates(const x_object *object, const x_template **list, UINT *count, UINT room)
{
	if (object->is_reference)
		return;
	list_template(object->of, list, count, room);
	for (UINT index = 0; index < object->count; ++index)
		x_list_templates(object->children[index], list, count, room);
}

/* The file in blocks of 32 KiB, each with its sizes before it. */
static BYTE *compress(const writer *from, size_t *size)
{
	enum { BLOCK = 32768 };
	const size_t body = from->size - 16;
	BYTE *const out = HeapAlloc(GetProcessHeap(), 0, 20 + (body / BLOCK + 1) * (BLOCK + 11));
	size_t at = 20;
	if (!out)
		return NULL;
	memcpy(out, from->data, 16);
	memcpy(out + 8, "bzip", 4);
	memcpy(out + 16, &(DWORD){(DWORD)from->size}, 4);
	for (size_t start = 0; start < body; start += BLOCK) {
		const size_t end = MIN(start + BLOCK, body);
		const size_t packed = mszip_deflate(from->data + 16, start, end, out + at + 4);
		const WORD counts[] = {(WORD)(end - start), (WORD)packed};
		memcpy(out + at, counts, 4);
		at += 4 + packed;
	}
	*size = at;
	return out;
}

BYTE *x_write(const x_template *const *templates, UINT template_count, x_object *const *objects, UINT object_count, DWORD format, size_t *size)
{
	writer to = {.text = (format & 3) == X_TEXT};
	put_text(&to, to.text ? "xof 0303txt 0032" : "xof 0303bin 0032");
	if (to.text)
		put_text(&to, "\r\n");
	for (UINT index = 0; index < template_count; ++index)
		write_template(&to, templates[index]);
	for (UINT index = 0; index < object_count; ++index) {
		write_object(&to, objects[index]);
		if (to.text)
			put_text(&to, "\r\n\r\n");
	}
	BYTE *out = to.failed ? NULL : to.data;
	*size = to.size;
	if (out && format & X_COMPRESSED)
		out = compress(&to, size);
	if (out != to.data)
		HeapFree(GetProcessHeap(), 0, to.data);
	return out;
}

/* ---- objects to write ---- */

/* The texts of the values, which are pointers in the program's memory, become the file's own. */
static BOOL own_texts(x_file *file, const x_template *of, BYTE **at)
{
	DWORD *const counts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (of->count + 1) * sizeof *counts);
	BOOL fine = counts != NULL;
	for (UINT index = 0; fine && index < of->count; ++index) {
		const x_member *const member = &of->members[index];
		for (ULONGLONG times = member_times(member, counts); fine && times; --times) {
			if (member->type == X_STRUCT) {
				fine = own_texts(file, member->of, at);
				continue;
			}
			if (member->type == X_STRING) {
				const char *from;
				memcpy(&from, *at, sizeof from);
				char *const own = x_copy_text(file, from ? from : "", from ? strlen(from) : 0);
				fine = own != NULL;
				memcpy(*at, &own, sizeof own);
			} else {
				counts[index] = whole_value(member->type, *at);
			}
			*at += types[member->type].size;
		}
	}
	HeapFree(GetProcessHeap(), 0, counts);
	return fine;
}

x_result x_make(x_file *file, const x_template *of, const char *name, const GUID *id, const void *data, size_t size, x_object **out)
{
	x_object *const own = x_alloc(file, sizeof *own);
	if (!own)
		return X_NO_MEMORY;
	if ((size && !data) || x_template_size(of, data, size) != size)
		return X_BAD_VALUE;
	own->of = of;
	own->size = size;
	own->data = x_alloc(file, size + 1);
	char *const copy = name ? x_copy_text(file, name, strlen(name)) : NULL;
	if (!own->data || (name && !copy))
		return X_NO_MEMORY;
	own->name = copy;
	if (id) {
		own->id = *id;
		own->has_id = TRUE;
	}
	if (size)
		memcpy(own->data, data, size);
	BYTE *at = own->data;
	if (!own_texts(file, of, &at))
		return X_NO_MEMORY;
	*out = own;
	return X_FINE;
}
