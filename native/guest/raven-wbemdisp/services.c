/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: a connection to a namespace, the queries on it and the methods run through it. */
#include "wbemdisp.h"

static const CLSID locator_class = {0x4590f811, 0x1d3a, 0x11d0, {0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};

/* ---- the text of queries ---- */

static WCHAR *joined(WCHAR *text, const WCHAR *more)
{
	const int length = lstrlenW(text), added = lstrlenW(more);
	WCHAR *const made = allocate((length + added + 1) * sizeof(WCHAR));
	if (made) {
		CopyMemory(made, text, length * sizeof(WCHAR));
		CopyMemory(made + length, more, added * sizeof(WCHAR));
	}
	release_memory(text);
	return made;
}

WCHAR *ties_query(const WCHAR *path, BOOL references, const WCHAR *tie, const WCHAR *result, const WCHAR *result_role, const WCHAR *role, BOOL classes, BOOL schema,
	const WCHAR *tie_qualifier, const WCHAR *qualifier)
{
	const struct {
		const WCHAR *name, *value;
	} terms[] = {{L" AssocClass = ", tie}, {L" ResultClass = ", result}, {L" ResultRole = ", result_role}, {L" Role = ", role}, {L" ClassDefsOnly", classes ? L" " : NULL},
		{L" SchemaOnly", schema ? L" " : NULL}, {L" RequiredAssocQualifier = ", tie_qualifier}, {L" RequiredQualifier = ", qualifier}};
	WCHAR *text = joined(copy_text(references ? L"REFERENCES OF {" : L"ASSOCIATORS OF {"), path ? path : L"");
	BOOL told = FALSE;
	int index;
	text = joined(text, L"}");
	for (index = 0; index < (int)ARRAYSIZE(terms); ++index)
		if (terms[index].value && *terms[index].value) {
			if (!told)
				text = joined(text, L" WHERE");
			text = joined(joined(text, terms[index].name), terms[index].value);
			told = TRUE;
		}
	return text;
}

/* ---- the members ---- */

static HRESULT WINAPI services_Get(services *self, BSTR path, LONG flags, IDispatch *values, void *out)
{
	IWbemClassObject *real = NULL;
	HRESULT status;
	*(void **)out = NULL;
	/* Without a path, a class to fill. */
	status = IWbemServices_GetObject(self->real, text_or_null(path), flags & WBEM_FLAG_USE_AMENDED_QUALIFIERS, NULL, &real, NULL);
	if (FAILED(status))
		return tell(status);
	status = object_new(real, self, out);
	IWbemClassObject_Release(real);
	return status;
}

static HRESULT WINAPI services_GetAsync(services *self, IDispatch *sink, BSTR path, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *object;
	const HRESULT status = services_Get(self, path, flags, values, &object);
	if (object) {
		sink_object(sink, object, context);
		IDispatch_Release(object);
	}
	return sink_done(sink, status, context);
}

static HRESULT WINAPI services_Delete(services *self, BSTR path, LONG flags, IDispatch *values)
{
	const BOOL instance = path && (StrChrW(path, '=') || StrChrW(path, '@'));
	return tell(instance ? IWbemServices_DeleteInstance(self->real, path, 0, NULL, NULL) : IWbemServices_DeleteClass(self->real, path, 0, NULL, NULL));
}

static HRESULT WINAPI services_DeleteAsync(services *self, IDispatch *sink, BSTR path, LONG flags, IDispatch *values, IDispatch *context)
{
	return sink_done(sink, services_Delete(self, path, flags, values), context);
}

static HRESULT WINAPI services_InstancesOf(services *self, BSTR name, LONG flags, IDispatch *values, void *out) { return set_instances(self, name, flags, out); }

static HRESULT WINAPI services_InstancesOfAsync(services *self, IDispatch *sink, BSTR name, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = set_instances(self, name, flags, &set);
	return sink_list(sink, status, set, context);
}

static HRESULT WINAPI services_SubclassesOf(services *self, BSTR name, LONG flags, IDispatch *values, void *out) { return set_classes(self, name, flags, out); }
