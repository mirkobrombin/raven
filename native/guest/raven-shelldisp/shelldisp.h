/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell automation component: Shell.Application and what it hands out, for scripts and for programs that use the shell by its objects.
 * Folders are those of the shell and, as on Windows, ZIP archives. */
#ifndef RAVEN_SHELLDISP_H
#define RAVEN_SHELLDISP_H

#ifndef UNICODE
#define UNICODE
#endif
#include "../raven-dual/dual.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <shldisp.h>
#include <exdisp.h>
#include <shlwapi.h>
#include <shellapi.h>

/* ---- place.c: something in a folder, of the shell or within an archive ---- */

typedef struct {
	/* An item of the shell, or of an archive the file it is in and its name there, with '/' and none at the end. */
	IShellItem *item;
	WCHAR *archive, *inner;
	BOOL folder;
	UINT64 size;
} place;

typedef struct {
	place **all;
	int count, room;
} places;

/* The place a value means: a path, the number of a special folder, or one of these objects; NULL if there is none. */
place *place_of(const VARIANT *value);
place *place_named(const WCHAR *path);
place *place_from(IShellItem *item);
place *place_inside(const WCHAR *archive, const WCHAR *inner, BOOL folder, UINT64 size);
place *place_copy(const place *self);
void place_free(place *self);
place *place_parent(const place *self);
place *place_child(const place *self, const WCHAR *name);
/* All that is in a folder, with what is hidden or not. */
void place_children(const place *self, BOOL hidden, places *out);
void places_add(places *list, place *one);
void places_free(places *list);
/* Texts for the caller to release: the name as the shell shows it, and the whole path. */
WCHAR *place_name(const place *self, BOOL shown);
WCHAR *place_path(const place *self);
DWORD place_attributes(const place *self);
BOOL place_details(const place *self, WIN32_FILE_ATTRIBUTE_DATA *out);
/* The kind of a file, such as "Text Document". */
void place_kind(const place *self, WCHAR *out, UINT capacity);
WCHAR *text_of(const WCHAR *text);
WCHAR *joined(const WCHAR *first, WCHAR between, const WCHAR *second);

/* ---- archive.c ---- */

BOOL archive_file(const WCHAR *path);
void archive_children(const WCHAR *archive, const WCHAR *inner, places *out);
/* Writes a file or a whole folder of an archive below a directory. */
HRESULT archive_extract(const place *from, const WCHAR *directory);
/* Puts a file or a whole directory into an archive, below one of its folders. */
HRESULT archive_add(const WCHAR *archive, const WCHAR *inner, const WCHAR *path);

/* ---- the objects ---- */

/* Each takes the place over, except where it is a shared one. */
HRESULT folder_create(place *where, IDispatch **out);
HRESULT item_create(place *what, IDispatch **out);
HRESULT items_create(places *list, IDispatch **out);
HRESULT verbs_create(const place *what, IDispatch **out);
HRESULT link_create(const WCHAR *path, IDispatch **out);
HRESULT windows_create(IDispatch **out);
HRESULT shell_create(IDispatch **out);
/* The place of an object of these, or NULL when it is another's, and all of them of a list. */
const place *item_place(IUnknown *object);
const places *items_places(IUnknown *object);
const place *folder_place(IUnknown *object);
/* Does with a file what its menu names; without a name what a double click does. */
HRESULT run_verb(const place *what, const WCHAR *verb, const WCHAR *arguments);

/* The text of a value, or NULL when it is left out. */
const WCHAR *given_text(const VARIANT *value);
LONG given_number(const VARIANT *value, LONG otherwise);

#endif
