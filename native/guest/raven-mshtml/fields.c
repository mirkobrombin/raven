/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: forms and their fields. A field is drawn here like the rest of the page; the one that is typed into has a window of the
 * system over it meanwhile. */
#include "page.h"

static node *of(object *self) { return (node *)self; }

/* ---- what fields hold ---- */

const WCHAR *input_type(const node *field)
{
	static const WCHAR *const kinds[] = {L"button", L"checkbox", L"file", L"hidden", L"image", L"password", L"radio", L"reset", L"submit"};
	const WCHAR *const type = attribute_of(field, L"type");
	int index;
	if (is_tag(field, L"button"))
		return type && (!lstrcmpiW(type, L"button") || !lstrcmpiW(type, L"reset")) ? (*type == 'b' || *type == 'B' ? L"button" : L"reset") : L"submit";
	for (index = 0; type && index < ARRAYSIZE(kinds); ++index)
		if (!lstrcmpiW(type, kinds[index]))
			return kinds[index];
	return L"text";
}

static BOOL has_type(const node *field, const WCHAR *type) { return is_tag(field, L"input") && !lstrcmpW(input_type(field), type); }
static BOOL is_check(const node *field) { return has_type(field, L"checkbox") || has_type(field, L"radio"); }

static BOOL is_push(const node *field)
{
	return has_type(field, L"button") || has_type(field, L"submit") || has_type(field, L"reset");
}

static BOOL is_typed(const node *field)
{
	return is_tag(field, L"textarea") || has_type(field, L"text") || has_type(field, L"password") || has_type(field, L"file");
}

BOOL is_disabled(const node *field)
{
	for (; field && field->type == NODE_ELEMENT; field = field->parent)
		if (attribute_of(field, L"disabled") && (field->tag->flags & TAG_FIELD || is_tag(field, L"fieldset") || is_tag(field, L"option")))
			return TRUE;
	return FALSE;
}

static WCHAR *markup_value(const node *field)
{
	if (is_tag(field, L"textarea")) {
		builder text = {0};
		const node *child;
		for (child = field->first; child; child = child->next)
			if (child->type == NODE_TEXT) {
				const WCHAR *at;
				for (at = child->text; *at; ++at) {
					if (*at == '\n' && (at == child->text || at[-1] != '\r'))
						add_char(&text, '\r');
					add_char(&text, *at);
				}
			}
		return text.text ? text.text : copy_text(L"");
	}
	if (attribute_of(field, L"value"))
		return copy_text(attribute_of(field, L"value"));
	return copy_text(is_check(field) ? L"on" : L"");
}

void option_text(const node *option, builder *into)
{
	write_text(option, into);
}

static WCHAR *option_value(const node *option)
{
	builder text = {0};
	if (attribute_of(option, L"value"))
		return copy_text(attribute_of(option, L"value"));
	option_text(option, &text);
	return text.text ? text.text : copy_text(L"");
}

WCHAR *field_value(node *field)
{
	if (is_tag(field, L"select")) {
		node *const option = select_option(field, select_index(field));
		return option ? option_value(option) : copy_text(L"");
	}
	if (is_tag(field, L"option"))
		return option_value(field);
	return field->changed && field->value ? copy_text(field->value) : markup_value(field);
}
