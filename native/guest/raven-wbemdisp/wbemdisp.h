/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: management instrumentation for scripts, over the interfaces of wbemprox and wmiutils. */
#ifndef RAVEN_WBEMDISP_H
#define RAVEN_WBEMDISP_H

#undef WINVER
#undef _WIN32_WINNT
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#ifndef UNICODE
#define UNICODE
#endif
#include "../raven-dual/dual.h"
#include <wbemcli.h>
#include <wbemdisp.h>
#include <wmiutils.h>
#include <shlwapi.h>
#include <olectl.h>
#include <stddef.h>

#define METHOD DISPATCH_METHOD
#define GET DISPATCH_PROPERTYGET
#define PUT DISPATCH_PROPERTYPUT
#define KIND(name, members, end, more, value) {{&IID_I##name}, members, ARRAYSIZE(members), end, more, value, L## #name}

/* main.c */
WCHAR *copy_text(const WCHAR *text);
/* Turns the status of a call into the error a script reads, with its description. */
HRESULT tell(HRESULT status);
/* Makes a BSTR of text that is none for those callers who tell NULL from empty. */
BSTR text_or_null(BSTR text);
HRESULT finish(void *made, void *out);

/* security.c */
/* Gives the security of an object, which is made when it is first asked for and kept in its place. */
HRESULT security_of(IDispatch **kept, void *out);

/* values.c: what a script holds and what the instrumentation does. */
typedef struct services services;
HRESULT to_script(VARIANT *value, services *of);
HRESULT from_script(const VARIANT *value, VARIANT *out);
HRESULT value_new(const WCHAR *name, const VARIANT *value, IDispatch **out);
HRESULT value_set_create(IDispatch **out);
/* Adds a value to such a set. */
HRESULT value_set_add(IDispatch *set, const WCHAR *name, const VARIANT *value);

/* services.c */
struct services {
	thing base;
	IWbemServices *real;
	IDispatch *security;
	WCHAR *server, *space;
};
HRESULT services_new(IWbemServices *real, const WCHAR *server, const WCHAR *space, services **out);
/* Connects to a namespace, of this computer and root\cimv2 when they are not told. */
HRESULT services_connect(const WCHAR *server, const WCHAR *space, services **out);
/* The list a query, an enumeration or an array of objects makes. */
HRESULT set_new(IEnumWbemClassObject *from, services *of, void *out);
HRESULT set_instances(services *of, const WCHAR *name, LONG flags, void *out);
HRESULT set_classes(services *of, const WCHAR *name, LONG flags, void *out);
HRESULT set_query(services *of, const WCHAR *text, LONG flags, void *out);
/* The query for the objects tied to one, or for the ties. */
WCHAR *ties_query(const WCHAR *path, BOOL references, const WCHAR *tie, const WCHAR *result, const WCHAR *result_role, const WCHAR *role, BOOL classes, BOOL schema,
	const WCHAR *tie_qualifier, const WCHAR *qualifier);
HRESULT events_new(services *of, const WCHAR *text, LONG flags, void *out);
/* Fills a list anew from what it was made of. */
HRESULT set_refresh(IDispatch *set);

/* object.c */
HRESULT object_new(IWbemClassObject *real, services *of, void *out);
IWbemClassObject *object_behind(IUnknown *any);
HRESULT object_refresh(IDispatch *object);
/* Calls a method with parameters in an object of their class. */
HRESULT run_method(services *of, const WCHAR *path, const WCHAR *method, IDispatch *parameters, LONG flags, void *out);
/* The path of an object, whole or as its namespace knows it. */
BSTR path_text(IWbemClassObject *real, BOOL whole);

/* members.c: the properties, qualifiers and methods of an object. */
HRESULT properties_new(IWbemClassObject *real, services *of, BOOL system, void *out);
HRESULT qualifiers_new(IWbemQualifierSet *real, void *out);
HRESULT methods_new(IWbemClassObject *real, services *of, void *out);
/* The class an object is of, or the object itself when it is one. */
HRESULT class_of(IWbemClassObject *real, services *of, IWbemClassObject **out);

/* path.c, datetime.c, sink.c, refresher.c */
HRESULT path_create(IDispatch **out);
HRESULT path_new(const WCHAR *text, void *out);
HRESULT datetime_create(IDispatch **out);
HRESULT sink_create(IDispatch **out);
HRESULT refresher_create(IDispatch **out);

/* What a sink hears: one object or, without one, the end. */
HRESULT sink_object(IDispatch *sink, IDispatch *object, IDispatch *context);
HRESULT sink_path(IDispatch *sink, IDispatch *path, IDispatch *context);
HRESULT sink_done(IDispatch *sink, HRESULT status, IDispatch *context);
/* Gives a sink all of a list, then its end. */
HRESULT sink_list(IDispatch *sink, HRESULT status, IDispatch *set, IDispatch *context);
/* Lets a sink hear of events until it is cancelled. */
HRESULT sink_events(IDispatch *sink, IDispatch *events, IDispatch *context);
/* Walks the objects of a list. */
IDispatch *set_at(IDispatch *set, int index);

/* moniker.c */
HRESULT moniker_class(REFIID riid, void **out);

#endif
