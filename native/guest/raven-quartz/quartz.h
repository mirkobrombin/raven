/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what the parts of quartz.dll, and the filters of qedit.dll, share. */
#pragma once

#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <cguid.h>
#include <mmreg.h>
#include <dshow.h>
#include <dvdmedia.h>
#include <string.h>

#define EXPORT __declspec(dllexport)

static inline BOOL same(REFGUID left, REFGUID right) { return !memcmp(left, right, sizeof(GUID)); }

/* The height of a picture is negative in a header when its first line comes first. */
static inline LONG magnitude(LONG value) { return value < 0 ? -value : value; }

/* The identity methods of an interface that is the member `member` of an object, over its functions `query`, `reference` and `release`. */
#define FACE_OF(object, iface, member, query, reference, release) \
static inline object *of_##member(iface *self) { return CONTAINING_RECORD(self, object, member); } \
static HRESULT WINAPI member##_query(iface *self, REFIID iid, void **out) { return query(of_##member(self), iid, out); } \
static ULONG WINAPI member##_reference(iface *self) { return reference(of_##member(self)); } \
static ULONG WINAPI member##_release(iface *self) { return release(of_##member(self)); }

/* The methods of IDispatch for the dual interfaces, which programs call through their tables. */
#define NO_DISPATCH(iface, member) \
static HRESULT WINAPI member##_type_count(iface *self, UINT *count) { (void)self; return count ? (*count = 0, S_OK) : E_POINTER; } \
static HRESULT WINAPI member##_type(iface *self, UINT index, LCID locale, ITypeInfo **out) \
{ \
	(void)self, (void)index, (void)locale; \
	return out ? (*out = NULL, E_NOTIMPL) : E_POINTER; \
} \
static HRESULT WINAPI member##_names(iface *self, REFIID iid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids) \
{ \
	(void)self, (void)iid, (void)names, (void)count, (void)locale, (void)ids; \
	return E_NOTIMPL; \
} \
static HRESULT WINAPI member##_invoke(iface *self, DISPID id, REFIID iid, LCID locale, WORD flags, DISPPARAMS *given, VARIANT *result, EXCEPINFO *failure, \
	UINT *wrong) \
{ \
	(void)self, (void)id, (void)iid, (void)locale, (void)flags, (void)given, (void)result, (void)failure, (void)wrong; \
	return E_NOTIMPL; \
}

/* ---- media types ---- */

HRESULT copy_type(AM_MEDIA_TYPE *to, const AM_MEDIA_TYPE *from);
void clear_type(AM_MEDIA_TYPE *type);
AM_MEDIA_TYPE *clone_type(const AM_MEDIA_TYPE *from);
void delete_type(AM_MEDIA_TYPE *type);
BOOL same_type(const AM_MEDIA_TYPE *left, const AM_MEDIA_TYPE *right);
/* Whether a type has what another one asks for; GUID_NULL there leaves a part open. */
BOOL fits_type(const AM_MEDIA_TYPE *type, const AM_MEDIA_TYPE *wanted);
/* The picture that a type of video describes, in its VIDEOINFOHEADER or VIDEOINFOHEADER2; NULL for another type. */
const BITMAPINFOHEADER *picture_of(const AM_MEDIA_TYPE *type);

/* ---- filters and pins ---- */

typedef struct filter filter;
typedef struct pin pin;

/* What a kind of pin does. Any but `accepts` may be NULL. */
typedef struct {
	BOOL (*accepts)(pin *self, const AM_MEDIA_TYPE *type);
	/* The types the pin offers, by index; VFW_S_NO_MORE_ITEMS after the last. */
	HRESULT (*offer)(pin *self, ULONG index, AM_MEDIA_TYPE *out);
	/* A connection with the type in `type` is made, before its buffers are, and one is over. */
	HRESULT (*joined)(pin *self);
	void (*left)(pin *self);
	/* The buffers an output pin needs. */
	void (*buffers)(pin *self, ALLOCATOR_PROPERTIES *wanted);
	/* The calls of an input pin, once the pin itself has seen to them. */
	HRESULT (*receive)(pin *self, IMediaSample *sample);
	HRESULT (*ended)(pin *self);
	void (*flush)(pin *self, BOOL begins);
	void (*segment)(pin *self);
	/* Interfaces beside those every pin has. */
	HRESULT (*query)(pin *self, REFIID iid, void **out);
	/* The output pin is read from through IAsyncReader, so no buffers are agreed on. */
	BOOL pulled;
} pin_class;
