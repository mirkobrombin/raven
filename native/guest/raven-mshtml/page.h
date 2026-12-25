/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: pages of HTML as objects for programs and scripts. What an object has is written once, as members that take and give
 * variants; the interfaces, which make_faces.py writes from the tool chain's headers, only lead there. All of a page lives on one thread. */
#ifndef RAVEN_MSHTML_PAGE_H
#define RAVEN_MSHTML_PAGE_H

#ifndef UNICODE
#define UNICODE
#endif
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <olectl.h>
#include <dispex.h>
#include <activscp.h>
#include <mshtml.h>
#include <mshtmdid.h>
#include <mshtmhst.h>
#include <mshtmcid.h>
#include <shlguid.h>
#include <urlmon.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <exdisp.h>
#include <shellapi.h>
#include <commctrl.h>
#include <mlang.h>
#include "../raven-html/html.h"
#include "members.h"

#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) ((type *)((char *)(address) - offsetof(type, field)))
#endif

typedef struct object object;
typedef struct node node;
typedef struct document document;
typedef struct window window;
typedef struct script_engine script_engine;

/* ---- objects ---- */

typedef HRESULT (*get_member)(object *self, VARIANT *out);
typedef HRESULT (*put_member)(object *self, VARIANT *value);
typedef HRESULT (*call_member)(object *self, VARIANT *args, int count, VARIANT *out);

/* How an attribute of the markup reads as a property. */
enum { AS_NOTHING, AS_TEXT, AS_VALUE, AS_NUMBER, AS_FLAG, AS_ADDRESS };

typedef struct {
	const WCHAR *name;
	get_member get;
	put_member put;
	call_member call;
	/* A member that is no more than an attribute has its name and kind here in place of functions, and the number when it is missing. */
	const WCHAR *attribute;
	int kind, otherwise;
} member;

enum { FACE_GET = 1, FACE_PUT = 2, FACE_CALL = 4 };

typedef struct {
	DISPID id;
	short member, flags;
} face_member;

typedef struct {
	const IID *iid;
	const void *methods;
	const face_member *members;
	int count;
} face;
#include "faces.h"

typedef struct class_info {
	/* The faces an object shows; the first is its IDispatch. */
	const face *const *faces;
	/* Tables of members, each ended by a row without a name; what an earlier one has hides the same in a later one. */
	const member *const *members;
	void (*destroy)(object *self);
	/* Names that come from the page, such as the elements of a form; TRUE with the value when there is one. */
	BOOL (*find)(object *self, const WCHAR *name, VARIANT *out);
	/* An assignment to a name no table has; S_FALSE leaves it to the object's own list. */
	HRESULT (*store)(object *self, const WCHAR *name, VARIANT *value);
	/* The interfaces programs may listen on, ended by NULL; without them the object fires nothing. */
	const IID *const *events;
	BOOL hears;
	/* Members of the interfaces that are no rows of a table but one of many alike, such as the properties of a style. */
	HRESULT (*read_any)(object *self, const WCHAR *name, VARIANT *out);
	HRESULT (*write_any)(object *self, const WCHAR *name, VARIANT *value);
	/* Called before a member is used, so that the page may catch up with what was written into it. */
	void (*prepare)(object *self, int index);
	/* Whether find would have a name and what a call of one does, for names that must not be read for that, such as the functions of a script.
	 * S_FALSE from the call leaves it to the value. */
	BOOL (*has)(object *self, const WCHAR *name);
	HRESULT (*call)(object *self, const WCHAR *name, WORD flags, VARIANT *args, int count, VARIANT *out);
	const member **map;
} class_info;

typedef struct {
	const void *methods;
	object *owner;
} slot;

typedef struct {
	WCHAR *name;
	VARIANT value;
	/* A name the page answers for; the value is asked each time. */
	BOOL found;
} extra;

typedef struct listener {
	struct listener *next;
	WCHAR *type;
	IDispatch *call;
	/* The one an "on" property holds, as opposed to those attached. */
	BOOL property;
} listener;

typedef struct sink {
	struct sink *next;
	IID iid;
	IUnknown *call;
	DWORD cookie;
} sink;

struct object {
	class_info *kind;
	LONG references;
	slot *slots;
	extra *extras;
	int extra_count;
	listener *listeners;
	sink *sinks;
};

/* The object behind any of its interfaces. */
static inline object *owner_of(const void *face) { return ((const slot *)face)->owner; }

void *object_create(class_info *kind, size_t size);
void object_add(object *self);
void object_drop(object *self);
HRESULT object_query(object *self, REFIID riid, void **out);
/* The first interface of an object, without another reference. */
IDispatch *object_dispatch(object *self);
/* The object of this library behind an interface of any caller, or NULL. */
object *object_from(IUnknown *any);
HRESULT object_read(object *self, int index, VARIANT *out);
HRESULT object_write(object *self, int index, VARIANT *value);
HRESULT object_call(object *self, int index, VARIANT *args, int count, VARIANT *out);
/* The member of this name, or -1. */
int member_index(const WCHAR *name, BOOL exact);
HRESULT object_read_name(object *self, const WCHAR *name, VARIANT *out);
HRESULT object_write_name(object *self, const WCHAR *name, VARIANT *value);
/* A name only this object has, given to it by a script. */
BOOL object_own(object *self, const WCHAR *name, VARIANT *out);
extern const WCHAR *const member_names[];

/* What the generated interfaces call. */
HRESULT WINAPI face_QueryInterface(void *face, REFIID riid, void **out);
ULONG WINAPI face_AddRef(void *face);
ULONG WINAPI face_Release(void *face);
HRESULT WINAPI face_GetTypeInfoCount(void *face, UINT *count);
HRESULT WINAPI face_GetTypeInfo(void *face, UINT index, LCID locale, ITypeInfo **out);
HRESULT WINAPI face_GetIDsOfNames(void *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids);
HRESULT WINAPI face_Invoke(void *face, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info, UINT *wrong);
HRESULT face_get(void *face, int member, VARTYPE type, const IID *iid, void *out);
HRESULT face_put(void *face, int member, VARIANT *values);
HRESULT face_call(void *face, int member, VARIANT *values, int count, VARTYPE type, const IID *iid, void *out);

extern const face face_dispatch;

/* ---- values ---- */

void *allocate(size_t size);
void *resize(void *block, size_t size);
void release_memory(void *block);
WCHAR *copy_text(const WCHAR *from);
WCHAR *copy_part(const WCHAR *from, int length);
char *narrow(const WCHAR *text, int length);
WCHAR *widen(const char *text, int length, UINT page);

typedef struct {
	WCHAR *text;
	int length, room;
} builder;

void add_text(builder *into, const WCHAR *text);
void add_part(builder *into, const WCHAR *text, int length);
void add_char(builder *into, WCHAR one);
/* Takes the text out as a string and leaves the builder empty. */
BSTR take_string(builder *from);

HRESULT give_text(VARIANT *out, const WCHAR *text);
HRESULT give_number(VARIANT *out, LONG value);
HRESULT give_flag(VARIANT *out, BOOL value);
/* Gives an object and with it the caller's reference; without an object it gives null. */
HRESULT give_object(VARIANT *out, object *made);
HRESULT give_shared(VARIANT *out, object *kept);
/* Reads of arguments that never fail: what cannot be converted reads as empty. The text is freed with SysFreeString. */
BSTR text_of(const VARIANT *value);
LONG number_of(const VARIANT *value, LONG otherwise);
BOOL flag_of(const VARIANT *value);
IDispatch *dispatch_of(const VARIANT *value);
BOOL is_missing(const VARIANT *args, int count, int index);

/* ---- the tree ---- */

/* What a tag means to the page. */
enum { TAG_VOID = 1, TAG_BLOCK = 2, TAG_RAW = 4, TAG_FIELD = 8 };

typedef struct {
	const WCHAR *name;
	class_info *kind;
	int flags;
} tag_info;

typedef struct {
	WCHAR *name, *value;
} attribute;

struct node {
	object base;
	document *page;
	int type;
	const tag_info *tag;
	/* The tag in small letters, or the text of what is no element. */
	WCHAR *text;
	node *parent, *first, *last, *next, *previous;
	attribute *attributes;
	int attribute_count;
	/* The number the layout knows the element by. */
	int number;
	/* What the user or a script made of a field, apart from its markup. */
	WCHAR *value;
	BOOL changed, checked, checked_set, ready;
	int chosen;
	HWND control;
	/* A frame's document, or the object an element holds. */
	document *content;
	IUnknown *held;
	void *held_site;
	struct picture *picture;
};

extern class_info document_class, text_class, comment_class, fragment_class, attribute_class;
const tag_info *find_tag(const WCHAR *name);
