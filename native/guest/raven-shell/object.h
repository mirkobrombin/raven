/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the objects of the shell share. An object starts with its count of references and the table of its
 * interfaces; each interface is a face of it, which leads back to the object, so that all of them count and answer alike. */
#pragma once

#include "items.h"

#include <stddef.h>

typedef struct Object Object;

typedef struct {
	const void *methods;
	Object *object;
} Face;

/* The first one also is the object's IUnknown; a null identifier ends the table. An identifier may stand twice, for a derived interface
 * and what it derives from. */
typedef struct {
	const IID *iid;
	SIZE_T offset;
	const void *methods;
} FaceEntry;

struct Object {
	LONG references;
	const FaceEntry *faces;
	/* Gives back what the object holds; its own memory goes after. */
	void (*end)(Object *self);
};

#define FACE(type, member, iid, table) {&iid, offsetof(type, member), &table}
#define NO_FACE {NULL, 0, NULL}

/* The object a face belongs to, whose first member is the Object. */
#define OBJECT_OF(type, face) ((type *)((const Face *)(face))->object)

/* The first methods of every interface. */
HRESULT STDMETHODCALLTYPE raven_face_query(void *face, REFIID iid, void **out);
ULONG STDMETHODCALLTYPE raven_face_reference(void *face);
ULONG STDMETHODCALLTYPE raven_face_release(void *face);
#define UNKNOWN_METHODS (void *)raven_face_query, (void *)raven_face_reference, (void *)raven_face_release

/* An object without anything but one reference, which raven_hand_out trades for the interface the caller asked for. */
void *raven_new_object(SIZE_T size, const FaceEntry *faces, void (*end)(Object *self));
HRESULT raven_hand_out(void *object, REFIID iid, void **out);

/* Text for the caller to free with CoTaskMemFree, and a copy that ends with the object that holds it. */
WCHAR *raven_text(const WCHAR *text);
HRESULT raven_keep_text(WCHAR **place, const WCHAR *text);
