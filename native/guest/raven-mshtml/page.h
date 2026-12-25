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
