/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven management instrumentation component: what its parts share. The objects, paths, queries and namespaces are in wmi.c; the classes of
 * the system, its processes, firmware and display there too, and the others by what they tell about: disks.c, network.c, hardware.c,
 * software.c, and registry.c for the classes that are all methods. */
#ifndef RAVEN_WMI_H
#define RAVEN_WMI_H

#define CINTERFACE
#define COBJMACROS
#define CONST_VTABLE
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <wbemcli.h>

void *wmi_alloc(SIZE_T size);
void *wmi_grow(void *block, SIZE_T size);
void wmi_free(void *block);
WCHAR *wmi_copy(const WCHAR *text, int length);
BOOL same_text(const WCHAR *left, const WCHAR *right);

/* A growing string for the text of paths, queries and objects. */
typedef struct text_builder {
	WCHAR *text;
	int length, room;
} text_builder;

void append(text_builder *builder, const WCHAR *text, int length);
void append_number(text_builder *builder, ULONGLONG value, BOOL negative);
const WCHAR *built(text_builder *builder);

/* ---- classes ---- */

/* A property of a class's name and CIM type; the first property marked key names the instance. */
typedef struct class_property {
	const WCHAR *name;
	CIMTYPE type;
	BOOL key;
} class_property;

typedef struct class_object class_object;
typedef struct instance_list instance_list;
typedef struct class_schema class_schema;

/* A method of a class, with the classes of its parameters, either NULL without any. The target is the class for a method that belongs to it
 * alone and an instance for the others. */
typedef struct class_method {
	const WCHAR *name;
	const class_schema *in, *out;
	BOOL fixed;
	HRESULT (*call)(const class_object *target, const class_object *in, class_object *out);
} class_method;

struct class_schema {
	const WCHAR *name;
	const class_property *properties;
	ULONG count;
	void (*fill)(const class_schema *schema, instance_list *list);
	const class_method *methods;
	ULONG method_count;
	/* The namespace below root it is in, NULL for cimv2. */
	const WCHAR *space;
};

#define PROPERTIES(list) list, ARRAYSIZE(list)

struct class_object {
	IWbemClassObject IWbemClassObject_iface;
	LONG refs;
	const class_schema *schema;
	VARIANT *values;
	BOOL instance;
	/* Where BeginEnumeration left the walk over the properties, the system ones first, and what it was asked for. */
	LONG position, enumeration;
	/* The same for BeginMethodEnumeration. */
	ULONG method;
};

struct instance_list {
	class_object **objects;
	ULONG count;
	/* The one key a query or a path asks for, NULL when it asks for any; classes too large to list whole answer for that alone. */
	const WCHAR *wanted;
};

typedef struct schema_table {
	const class_schema *schemas;
	ULONG count;
} schema_table;
