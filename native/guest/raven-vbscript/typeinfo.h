/* SPDX-License-Identifier: MIT */
#ifndef RAVEN_VBSCRIPT_TYPEINFO_H
#define RAVEN_VBSCRIPT_TYPEINFO_H

#define COBJMACROS
#include <windows.h>
#include <oleauto.h>

/* What a script has of its own, told as type information: a dispatch interface whose methods are the script's procedures and whose
 * variables are its global ones. */
typedef struct {
	const WCHAR *name;
	DISPID id;
	/* A variable has neither parameters nor a result. */
	BOOL variable, returns;
	UINT param_count;
	WCHAR *const *params;
} script_member;

/* The language the information is of: the names of the interface and of its library, and the version. */
typedef struct {
	const WCHAR *interface_name, *library_name;
	WORD major, minor;
	/* Whether the names of parameters are told. */
	BOOL params_named;
} script_language;

/* A copy of the members as they are now; NULL when there is no memory. The language is kept by its address. */
ITypeInfo *script_type_info(const script_language *language, const script_member *members, UINT count);

#endif
