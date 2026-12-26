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

extern const schema_table disk_classes, network_classes, hardware_classes, software_classes, method_classes;
extern const class_method process_methods[];
#define PROCESS_METHODS 4

class_object *make_object(const class_schema *schema, BOOL instance);
void add_instance(instance_list *list, class_object *object);
const class_schema *find_schema(const WCHAR *space, const WCHAR *name, int length);
/* A value of an object by name; NULL when it has no such property. */
const VARIANT *value_of(const class_object *object, const WCHAR *name);
/* Its text, or NULL when it holds none. */
const WCHAR *text_of(const class_object *object, const WCHAR *name);
/* Its number, or what the caller takes for none. */
LONG number_of(const class_object *object, const WCHAR *name, LONG otherwise);
void put_text(class_object *object, const WCHAR *name, const WCHAR *text);
void put_number(class_object *object, const WCHAR *name, ULONGLONG value);
void put_time(class_object *object, const WCHAR *name, const FILETIME *moment);
/* Takes the array over. */
void put_array(class_object *object, const WCHAR *name, SAFEARRAY *array, VARTYPE type);
void put_texts(class_object *object, const WCHAR *name, const WCHAR *const *texts, ULONG count);
void put_bytes(class_object *object, const WCHAR *name, const void *bytes, ULONG count);
void put_numbers(class_object *object, const WCHAR *name, const LONG *numbers, ULONG count);
/* A reference to an instance of this namespace by its class and key. */
void put_reference(class_object *object, const WCHAR *name, const WCHAR *class_name, const WCHAR *key, const WCHAR *value);
void computer_name(WCHAR *name, DWORD size);
void registry_text(HKEY root, const WCHAR *key, const WCHAR *value, WCHAR *out, DWORD size);

/* ---- the firmware's tables ---- */

/* The SMBIOS tables of the firmware, as GetSystemFirmwareTable gives them: a header of four bytes and the length, then the structures,
 * each a formatted part followed by its strings, the last string ended by two zero bytes. */
typedef struct firmware_tables {
	BYTE *raw;
	const BYTE *data;
	DWORD size;
} firmware_tables;

void read_firmware(firmware_tables *tables);
/* The first structure of a type after the given one, or the first of all when that is NULL; *strings is where its strings begin. */
const BYTE *firmware_next(const firmware_tables *tables, const BYTE *after, BYTE type, const BYTE **strings);
const BYTE *firmware_structure(const firmware_tables *tables, BYTE type, const BYTE **strings);
void firmware_string(const firmware_tables *tables, const BYTE *structure, const BYTE *strings, DWORD offset, WCHAR *text, int size);

#endif
