/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* DirectX files (.x): templates, and objects whose values the templates describe. d3dxof.dll and d3dx9_43.dll each put their own interfaces
 * over what is here. */
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The reasons a file is refused, in the order both libraries number their own codes. */
typedef enum {
	X_FINE, X_BAD_OBJECT, X_BAD_VALUE, X_BAD_TYPE, X_NOT_FOUND, X_BAD_FILE_TYPE, X_BAD_VERSION, X_BAD_FLOAT_SIZE, X_BAD_FILE, X_PARSE_ERROR,
	X_NO_TEMPLATE, X_BAD_ARRAY_SIZE, X_BAD_REFERENCE, X_NO_MEMORY
} x_result;

typedef enum { X_WORD, X_DWORD, X_FLOAT, X_DOUBLE, X_CHAR, X_UCHAR, X_SWORD, X_SDWORD, X_STRING, X_STRUCT } x_type;

enum { X_DIMENSIONS = 8 };

typedef struct x_template x_template;

typedef struct {
	x_type type;
	const x_template *of;       /* of a X_STRUCT */
	const char *name;
	UINT dimensions;
	struct {
		BOOL is_member;         /* the size is the value of an earlier member instead of a number */
		DWORD value;
	} sizes[X_DIMENSIONS];
} x_member;

struct x_template {
	const char *name;
	GUID id;
	x_member *members;
	UINT count;
	BOOL open, restricted;      /* what may lie inside its objects: anything, or only the templates below */
	const char **allowed;
	GUID *allowed_ids;
	UINT allowed_count;
};

/* The values lie one after the other without gaps; a text is a pointer to it. */
typedef struct x_object {
	const x_template *of;
	const char *name;
	GUID id;
	BOOL has_id;
	BYTE *data;
	size_t size;
	struct x_object **children;
	UINT count, room;
	BOOL is_reference;          /* the name and id are those of `target`, which lies elsewhere in the file */
	struct x_object *target;
} x_object;

/* Everything a file has lives as long as the file does. */
typedef struct {
	LONG references;
	struct x_block *blocks;
	x_template **templates;
	UINT template_count, template_room;
	x_object top;               /* its children are the objects of the file */
	x_result failure;           /* why reading stopped after them, if it did */
	BOOL forgiving;             /* values that an object does not have are zeros instead of a mistake */
} x_file;

x_file *x_create(void);
void x_add(x_file *file);
void x_release(x_file *file);
void *x_alloc(x_file *file, size_t size);
char *x_copy_text(x_file *file, const char *text, size_t length);

x_result x_copy_templates(x_file *to, const x_file *from);
/* Reads templates, and with `objects` objects too. The objects before a mistake stay. */
x_result x_read(x_file *file, const void *data, size_t size, BOOL objects);
const x_template *x_template_by_id(const x_file *file, const GUID *id);
const x_template *x_template_by_name(const x_file *file, const char *name);
x_object *x_find(x_object *in, const char *name, const GUID *id);

/* What an object's reference leads to, or the object itself. */
static inline x_object *x_actual(x_object *object)
{
	return object && object->is_reference ? object->target : object;
}

/* A new object from values packed as above. */
x_result x_make(x_file *file, const x_template *of, const char *name, const GUID *id, const void *data, size_t size, x_object **out);
x_result x_make_reference(x_file *file, const char *name, const GUID *id, x_object **out);
x_result x_add_child(x_file *file, x_object *to, x_object *child);
size_t x_template_size(const x_template *of, const BYTE *data, size_t left);
size_t x_type_size(x_type type);
/* Where among the values the ones of a member lie. */
BOOL x_member_place(const x_template *of, const BYTE *data, size_t size, const char *name, size_t *start, size_t *length);

enum { X_BINARY, X_TEXT, X_COMPRESSED };

/* A file with these templates, then these objects; NULL without memory. The caller frees it from the process heap. */
BYTE *x_write(const x_template *const *templates, UINT template_count, x_object *const *objects, UINT object_count, DWORD format, size_t *size);
/* The templates that an object needs, each after the ones it uses itself, added to a list of all of them. */
void x_list_templates(const x_object *object, const x_template **list, UINT *count, UINT room);

/* Blocks of the MSZIP kind, each at most 32 KiB, whose matches reach back into the blocks before. */
BOOL mszip_inflate(const BYTE *from, size_t size, BYTE *out, size_t start, size_t end);
size_t mszip_deflate(const BYTE *all, size_t start, size_t end, BYTE *out);
