/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: a resource update on its way, shared by the files that read and write it. */
#pragma once
#include "ntdll_private.h"

typedef struct {
	/* A name in upper case, or none and a number. */
	WCHAR *text;
	WORD number;
} resource_key;

typedef struct {
	/* The type, the name and, as a number, the language. */
	resource_key keys[3];
	DWORD page, size;
	BYTE *data;
} resource;

typedef struct {
	WCHAR *path;
	resource *list;
	SIZE_T count, room;
} update;

/* What the headers of a file in memory say; the fields both widths have at different places are found by their offsets. */
typedef struct {
	BYTE *bytes;
	DWORD size;
	IMAGE_FILE_HEADER *header;
	IMAGE_OPTIONAL_HEADER32 *optional;
	IMAGE_DATA_DIRECTORY *directories;
	IMAGE_SECTION_HEADER *sections;
} image;

int compare_keys(const resource_key *left, const resource_key *right);
BOOL read_headers(image *file);
/* The section an address of the image is in, or -1. */
int section_at(const image *file, DWORD address);
/* The whole of a file, for release(). */
BYTE *read_file(const WCHAR *path, DWORD *size);
void free_update(update *file);
