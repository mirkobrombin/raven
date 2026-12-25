/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: what nodes and elements have, and the tags of the language with their classes. */
#include "page.h"

static node *of(object *self) { return (node *)self; }

static BSTR text_argument(const VARIANT *args, int count, int index)
{
	return index < count ? text_of(args + index) : SysAllocString(L"");
}

/* ---- properties that are attributes ---- */

HRESULT reflect_get(node *self, const member *how, VARIANT *out)
{
	const WCHAR *const value = attribute_of(self, how->attribute);
	switch (how->kind) {
	case AS_FLAG:
		return give_flag(out, value != NULL);
	case AS_NUMBER:
		return give_number(out, value && (StrChrW(L"+-0123456789", *value) && *value) ? StrToIntW(value) : how->otherwise);
	case AS_VALUE:
		if (value && *value && !value[StrSpnW(value, L"0123456789")])
			return give_number(out, StrToIntW(value));
		return give_text(out, value ? value : L"");
	case AS_ADDRESS: {
		WCHAR *const whole = value ? join_address(self->page, value) : NULL;
		const HRESULT status = give_text(out, whole ? whole : L"");
		release_memory(whole);
		return status;
	}
	default:
		return give_text(out, value ? value : L"");
	}
}

HRESULT reflect_put(node *self, const member *how, VARIANT *value)
{
	if (how->kind == AS_FLAG) {
		if (flag_of(value))
			set_attribute(self, how->attribute, how->attribute);
		else
			drop_attribute(self, how->attribute);
	} else {
		const BSTR text = text_of(value);
		set_attribute(self, how->attribute, text);
		SysFreeString(text);
	}
	return S_OK;
}

/* ---- nodes ---- */

HRESULT give_node(VARIANT *out, node *one) { return give_shared(out, one ? &one->base : NULL); }

node *node_of(const VARIANT *value)
{
	object *const one = value->vt == VT_UNKNOWN || value->vt == VT_DISPATCH ? object_from(value->punkVal) : NULL;
	const class_info *const kind = one ? one->kind : NULL;
	return kind && kind->members[0] && (kind->members[0] == node_members || kind->members[1] == node_members) ? (node *)one : NULL;
}

static HRESULT node_type(object *self, VARIANT *out) { return give_number(out, of(self)->type); }

static HRESULT node_name(object *self, VARIANT *out)
{
	node *const one = of(self);
	HRESULT status;
	switch (one->type) {
	case NODE_TEXT: return give_text(out, L"#text");
	case NODE_COMMENT: return give_text(out, L"#comment");
	case NODE_DOCUMENT: return give_text(out, L"#document");
	case NODE_DOCUMENT_FRAGMENT: return give_text(out, L"#document-fragment");
	default: break;
	}
	status = give_text(out, one->text);
	if (SUCCEEDED(status) && one->type == NODE_ELEMENT)
		CharUpperW(out->bstrVal);
	return status;
}

static HRESULT node_value(object *self, VARIANT *out)
{
	const node *const one = of(self);
	out->vt = VT_NULL;
	return one->type == NODE_TEXT || one->type == NODE_COMMENT ? give_text(out, one->text) : S_OK;
}
