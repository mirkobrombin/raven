/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Faces: an object of one side presenting an interface of the other. A face presents one interface over the target interfaces of an
 * object that hold its methods: Windows.UI.Xaml's over microsoft-ui-xaml's objects, and microsoft-ui-xaml's over an app's own objects
 * (its delegates, its overrides, the interfaces it implements for the framework to call).
 *
 * - A face holds a reference to its owner, the object's IUnknown, and to each target it found. IUnknown, IInspectable and any interface
 *   but its own it answers with the owner's, so the object keeps one identity; one the owner lacks it answers with another face.
 * - Faces are tear-offs: each request makes a new one, and nothing caches them.
 * - scripts/generate-uwp-xaml.py writes the kinds of faces and their methods (faces.c), from the metadata of both sides. */
#ifndef RAVEN_XAML_FACE_H
#define RAVEN_XAML_FACE_H

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <unknwn.h>

typedef struct HSTRING__ *HSTRING;

struct face_kind {
	const GUID *iid;
	const void *const *table;
	unsigned target_count;
	const GUID *const *targets; /* the first is the witness: the object must answer it for the face to be made */
	unsigned char windows; /* presents a Windows.UI.Xaml interface, which microsoft-ui-xaml's objects may be asked for */
	unsigned char outer_first; /* an override interface: an app's outer object answers it with a face before its inner one can */
};

struct face {
	const void *const *table;
	LONG refs;
	IUnknown *owner;
	const struct face_kind *kind;
	void *targets[];
};

extern const struct face_kind face_kinds[];
extern const unsigned face_kind_count;

HRESULT STDMETHODCALLTYPE face_query(struct face *self, REFIID iid, void **out);
ULONG STDMETHODCALLTYPE face_add(struct face *self);
ULONG STDMETHODCALLTYPE face_drop(struct face *self);
HRESULT STDMETHODCALLTYPE face_iids(struct face *self, ULONG *count, GUID **iids);
HRESULT STDMETHODCALLTYPE face_class_name(struct face *self, HSTRING *name);
HRESULT STDMETHODCALLTYPE face_trust(struct face *self, int *level);

#define FACE_DELEGATE (const void *)face_query, (const void *)face_add, (const void *)face_drop
#define FACE_INSPECTABLE FACE_DELEGATE, (const void *)face_iids, (const void *)face_class_name, (const void *)face_trust

/* The kind of face that presents an interface, or NULL. */
const struct face_kind *face_kind_of(REFIID iid);
/* A face of an object presenting an interface; windows limits it to Windows.UI.Xaml's. */
HRESULT face_make(IUnknown *object, REFIID iid, BOOL windows, void **out);
/* The object as the interface asked for: its own, or a face of it. A null object gives null. */
HRESULT face_cross(void *object, REFIID iid, void **out);
/* face_cross for what a method gave back: the reference to the object given is dropped either way. */
HRESULT face_cross_out(void *object, REFIID iid, void **out);
/* An app's outer object as microsoft-ui-xaml asks it, when it composes one of its classes. */
HRESULT face_outer(void *object, void **out);
void face_release(void *object);
HRESULT face_missing(struct face *self, const char *method);

/* microsoft-ui-xaml's activation factory of a class, by its name in Microsoft.UI.Xaml, from xaml.c. */
HRESULT xaml_factory(const WCHAR *name, UINT32 length, void **factory);

#endif
