/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: styles as objects: those of an element, those that it came to have, and those of the rules of a sheet. */
#include "page.h"

/* ---- declarations ---- */

typedef struct {
	int name, name_length, value, value_length, end;
} declaration;

/* The next "name: value" of a list, from a place in it. */
static BOOL next_declaration(const WCHAR *text, int *at, declaration *out)
{
	int place = *at, inside = 0;
	WCHAR quote = 0;
	while (text[place] == ';' || StrChrW(L" \t\r\n", text[place] ? text[place] : 'x'))
		++place;
	if (!text[place])
		return FALSE;
	out->name = place;
	out->value = 0;
	for (; text[place] && (quote || inside || text[place] != ';'); ++place) {
		if (quote)
			quote = text[place] == quote ? 0 : quote;
		else if (text[place] == '"' || text[place] == '\'')
			quote = text[place];
		else if (text[place] == '(')
			++inside;
		else if (text[place] == ')' && inside)
			--inside;
		else if (text[place] == ':' && !out->value)
			out->value = place + 1;
	}
	out->end = text[place] ? place + 1 : place;
	*at = out->end;
	if (!out->value)
		out->value = place;
	out->name_length = out->value - out->name - (out->value != place || (place && text[place - 1] == ':'));
	while (out->name_length > 0 && StrChrW(L" \t\r\n", text[out->name + out->name_length - 1]))
		--out->name_length;
	while (out->value < place && StrChrW(L" \t\r\n", text[out->value]))
		++out->value;
	out->value_length = place - out->value;
	while (out->value_length > 0 && StrChrW(L" \t\r\n", text[out->value + out->value_length - 1]))
		--out->value_length;
	return TRUE;
}

static BOOL is_named(const WCHAR *text, const declaration *one, const WCHAR *name)
{
	return one->name_length == lstrlenW(name) && !StrCmpNIW(text + one->name, name, one->name_length);
}

/* How long the word at the start of a value is; one such as rgb(1, 2, 3) has spaces of its own. */
static int word_length(const WCHAR *at)
{
	int length = 0, inside = 0;
	for (; at[length] && (inside > 0 || !StrChrW(L" \t\r\n", at[length])); ++length)
		inside += at[length] == '(' ? 1 : at[length] == ')' ? -1 : 0;
	return length;
}

/* The part of "1px 2px" that a side takes: top, right, bottom, left. */
static WCHAR *side_of(const WCHAR *value, int side)
{
	int starts[4], lengths[4], count = 0;
	static const char order[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
	const WCHAR *at = value;
	while (count < 4 && *(at += StrSpnW(at, L" \t"))) {
		starts[count] = (int)(at - value);
		lengths[count] = word_length(at);
		at += lengths[count++];
	}
	return count ? copy_part(value + starts[(int)order[count - 1][side]], lengths[(int)order[count - 1][side]]) : NULL;
}

/* The width, the style or the color among the words of a border, which come in any order. */
static WCHAR *border_word(const WCHAR *value, const WCHAR *what)
{
	static const WCHAR *const widths[] = {L"thin", L"medium", L"thick"};
	static const WCHAR *const styles[] = {L"none", L"hidden", L"dotted", L"dashed", L"solid", L"double", L"groove", L"ridge", L"inset", L"outset"};
	const WCHAR *at = value;
	while (*(at += StrSpnW(at, L" \t\r\n"))) {
		const WCHAR *kind = L"color";
		const int length = word_length(at);
		int index;
		if (StrChrW(L"0123456789.", *at))
			kind = L"width";
		for (index = 0; index < ARRAYSIZE(widths); ++index)
			if (length == lstrlenW(widths[index]) && !StrCmpNIW(at, widths[index], length))
				kind = L"width";
		for (index = 0; index < ARRAYSIZE(styles); ++index)
			if (length == lstrlenW(styles[index]) && !StrCmpNIW(at, styles[index], length))
				kind = L"style";
		if (!lstrcmpW(kind, what))
			return copy_part(at, length);
		at += length;
	}
	return NULL;
}

/* What a declaration that stands for several properties, such as "border: 2px solid", says of one of them. */
static WCHAR *share_of(const WCHAR *declarations, const declaration *one, const WCHAR *property)
{
	static const WCHAR *const sides[] = {L"top", L"right", L"bottom", L"left"};
	const WCHAR *const rest = StrChrW(property, '-');
	const int length = rest ? (int)(rest - property) : 0;
	WCHAR family[8], group[32], *value, *made = NULL;
	const WCHAR *word = rest ? rest + 1 : NULL;
	int side;
	if (!rest || length >= ARRAYSIZE(family) || one->name_length < length)
		return NULL;
	lstrcpynW(family, property, length + 1);
	if (lstrcmpW(family, L"margin") && lstrcmpW(family, L"padding") && lstrcmpW(family, L"border"))
		return NULL;
	for (side = 0; side < 4 && StrCmpNW(word, sides[side], lstrlenW(sides[side])); ++side)
		;
	if (!(value = copy_part(declarations + one->value, one->value_length)))
		return NULL;
	if (lstrcmpW(family, L"border")) {
		if (side < 4 && !lstrcmpW(word, sides[side]) && is_named(declarations, one, family))
			made = side_of(value, side);
	} else if (side < 4) {
		const WCHAR *const what = word[lstrlenW(sides[side])] ? word + lstrlenW(sides[side]) + 1 : NULL;
		wsprintfW(group, L"border-%s", sides[side]);
		if (is_named(declarations, one, L"border"))
			made = what ? border_word(value, what) : copy_text(value);
		else if (what && is_named(declarations, one, group))
			made = border_word(value, what);
		else if (what && lstrlenW(what) < 16 && (wsprintfW(group, L"border-%s", what), is_named(declarations, one, group)))
			made = side_of(value, side);
	} else if (is_named(declarations, one, L"border")) {
		made = border_word(value, word);
	}
	release_memory(value);
	return made;
}

/* The last of several counts, whether it names the property or a group that has it. */
WCHAR *style_value(const WCHAR *declarations, const WCHAR *property)
{
	declaration one;
	WCHAR *found = NULL;
	int at = 0;
	while (declarations && next_declaration(declarations, &at, &one)) {
		WCHAR *const value = is_named(declarations, &one, property) ? copy_part(declarations + one.value, one.value_length) :
			share_of(declarations, &one, property);
		if (value) {
			release_memory(found);
			found = value;
		}
	}
	return found;
}

/* The list with a property changed, added, or, without a value, taken out. */
static BSTR style_changed(const WCHAR *declarations, const WCHAR *property, const WCHAR *value)
{
	builder made = {0};
	declaration one;
	int at = 0;
	BOOL done = !value || !*value;
	while (next_declaration(declarations, &at, &one)) {
		const BOOL same = is_named(declarations, &one, property);
		if (same && done)
			continue;
		if (made.length)
			add_text(&made, L"; ");
		add_part(&made, declarations + one.name, one.name_length);
		add_text(&made, L": ");
		if (same)
			add_text(&made, value);
		else
			add_part(&made, declarations + one.value, one.value_length);
		done = done || same;
	}
	if (!done) {
		if (made.length)
			add_text(&made, L"; ");
		add_text(&made, property);
		add_text(&made, L": ");
		add_text(&made, value);
	}
	return take_string(&made);
}

/* ---- sheets ---- */

BOOL is_sheet(const node *one)
{
	return is_tag(one, L"style") || (is_tag(one, L"link") && attribute_of(one, L"rel") && StrStrIW(attribute_of(one, L"rel"), L"stylesheet") &&
		!StrStrIW(attribute_of(one, L"rel"), L"alternate"));
}

/* The text of a sheet: that of its element, or of the address it is at. */
static WCHAR *sheet_text(const node *owner)
{
	builder text = {0};
	const node *child;
	if (owner->value)
		return copy_text(owner->value);
	if (is_tag(owner, L"link")) {
		WCHAR *const address = join_address(owner->page, attribute_of(owner, L"href") ? attribute_of(owner, L"href") : L"");
		WCHAR *kind = NULL, *made = NULL;
		DWORD size = 0;
		BYTE *const bytes = address ? fetch(address, &size, &kind) : NULL;
		if (bytes)
			made = decode_text(bytes, size, kind, NULL);
		release_memory(bytes);
		release_memory(kind);
		release_memory(address);
		return made ? made : copy_text(L"");
	}
	for (child = owner->first; child; child = child->next)
		if (child->type == NODE_TEXT)
			add_text(&text, child->text);
	return text.text ? text.text : copy_text(L"");
}

static void put_sheet_text(node *owner, const WCHAR *text)
{
	if (is_tag(owner, L"link")) {
		release_memory(owner->value);
		owner->value = copy_text(text);
		page_changed(owner->page);
	} else {
		VARIANT value;
		VariantInit(&value);
		value.vt = VT_BSTR;
		value.bstrVal = SysAllocString(text);
		object_write_name(&owner->base, L"textContent", &value);
		VariantClear(&value);
	}
}

typedef struct {
	int selector, selector_length, body, body_length, end;
} rule;

static int skip_comment(const WCHAR *text, int at)
{
	const WCHAR *const end = StrStrW(text + at + 2, L"*/");
	return end ? (int)(end - text) + 2 : at + lstrlenW(text + at);
}

/* The next rule of a sheet, without what an @ begins and the marks of old pages around their styles. */
static BOOL next_rule(const WCHAR *text, int *at, rule *out)
{
	int place = *at, depth;
	for (;;) {
		while (text[place] && StrChrW(L" \t\r\n;}", text[place]))
			++place;
		if (text[place] == '/' && text[place + 1] == '*')
			place = skip_comment(text, place);
		else if (!StrCmpNW(text + place, L"<!--", 4))
			place += 4;
		else if (!StrCmpNW(text + place, L"-->", 3))
			place += 3;
		else if (text[place] == '@') {
			while (text[place] && text[place] != ';' && text[place] != '{')
				++place;
			if (text[place] == '{')
				for (depth = 0; text[place]; ++place) {
					depth += text[place] == '{' ? 1 : text[place] == '}' ? -1 : 0;
					if (!depth)
						break;
				}
			if (text[place])
				++place;
		} else {
			break;
		}
	}
	if (!text[place])
		return FALSE;
	out->selector = place;
	while (text[place] && text[place] != '{')
		++place;
	if (!text[place])
		return FALSE;
	out->selector_length = place - out->selector;
	while (out->selector_length > 0 && StrChrW(L" \t\r\n", text[out->selector + out->selector_length - 1]))
		--out->selector_length;
	out->body = ++place;
	while (text[place] && text[place] != '}')
		place = text[place] == '/' && text[place + 1] == '*' ? skip_comment(text, place) : place + 1;
	out->body_length = place - out->body;
	*at = out->end = text[place] ? place + 1 : place;
	return TRUE;
}

static BOOL find_rule(const WCHAR *text, int index, rule *out)
{
	int at = 0;
	while (next_rule(text, &at, out))
		if (!index--)
			return TRUE;
	return FALSE;
}

/* ---- the styles of an element, of a rule, and those in effect ---- */

enum { STYLE_OWN, STYLE_CURRENT, STYLE_RULE };

typedef struct {
	object base;
	node *owner;
	int kind, index;
} style;

static style *of(object *self) { return (style *)self; }

static void destroy_style(object *self) { object_drop(&of(self)->owner->base); }

static WCHAR *declarations_of(const style *self)
{
	if (self->kind == STYLE_RULE) {
		WCHAR *const whole = sheet_text(self->owner), *made = NULL;
		rule found;
		if (whole && find_rule(whole, self->index, &found))
			made = copy_part(whole + found.body, found.body_length);
		release_memory(whole);
		return made ? made : copy_text(L"");
	}
	return copy_text(attribute_of(self->owner, L"style") ? attribute_of(self->owner, L"style") : L"");
}

static HRESULT put_declarations(const style *self, const WCHAR *text)
{
	if (self->kind == STYLE_CURRENT)
		return E_ACCESSDENIED;
	if (self->kind == STYLE_RULE) {
		WCHAR *const whole = sheet_text(self->owner);
		rule found;
		builder made = {0};
		if (!whole || !find_rule(whole, self->index, &found)) {
			release_memory(whole);
			return E_FAIL;
		}
		add_part(&made, whole, found.body);
		add_text(&made, text);
		add_text(&made, whole + found.body + found.body_length);
		put_sheet_text(self->owner, made.text);
		release_memory(made.text);
		release_memory(whole);
		return S_OK;
	}
	set_attribute(self->owner, L"style", text);
	return S_OK;
}

/* A property by the name scripts have for it: "marginTop" is "margin-top". */
static void css_name(const WCHAR *name, WCHAR *out, int room)
{
	int length = 0;
	if (!lstrcmpiW(name, L"styleFloat") || !lstrcmpiW(name, L"cssFloat"))
		name = L"float";
	if (!StrCmpNW(name, L"ms", 2) && name[2] >= 'A' && name[2] <= 'Z')
		out[length++] = '-';
	for (; *name && length < room - 2; ++name) {
		if (*name >= 'A' && *name <= 'Z')
			out[length++] = '-';
		out[length++] = *name >= 'A' && *name <= 'Z' ? *name + 'a' - 'A' : *name;
	}
	out[length] = 0;
}

static WCHAR *current_value(const style *self, const WCHAR *property)
{
	char *const name = narrow(property, -1), text[512];
	WCHAR *made = NULL;
	if (name && update_layout(self->owner->page) && self->owner->number >= 0 &&
		html_computed(self->owner->page->layout, self->owner->number, name, text, sizeof text))
		made = widen(text, -1, CP_UTF8);
	release_memory(name);
	return made ? made : style_value(attribute_of(self->owner, L"style"), property);
}

static HRESULT read_style(object *self, const WCHAR *name, VARIANT *out)
{
	WCHAR property[64], *value, *list;
	HRESULT status;
	css_name(name, property, ARRAYSIZE(property));
	if (of(self)->kind == STYLE_CURRENT) {
		value = current_value(of(self), property);
	} else {
		list = declarations_of(of(self));
		value = style_value(list, property);
		release_memory(list);
	}
	if (value && !lstrcmpW(property, L"z-index") && *value && !value[StrSpnW(value, L"-0123456789")])
		status = give_number(out, StrToIntW(value));
	else
		status = give_text(out, value ? value : L"");
	release_memory(value);
	return status;
}

/* Whether a bare number is a length in pixels for a property. */
static BOOL takes_length(const WCHAR *property)
{
	static const WCHAR *const names[] = {L"left", L"top", L"right", L"bottom", L"width", L"height", L"font-size", L"letter-spacing", L"word-spacing",
		L"text-indent", L"min-width", L"min-height", L"max-width", L"max-height", L"border-spacing"};
	int index;
	for (index = 0; index < ARRAYSIZE(names); ++index)
		if (!lstrcmpW(names[index], property))
			return TRUE;
	return !StrCmpNW(property, L"margin", 6) || !StrCmpNW(property, L"padding", 7) || (!StrCmpNW(property, L"border", 6) && StrStrW(property, L"width"));
}

static HRESULT change_style(object *self, const WCHAR *property, const WCHAR *value)
{
	WCHAR *const list = declarations_of(of(self));
	const BSTR made = style_changed(list, property, value);
	const HRESULT status = made ? put_declarations(of(self), made) : E_OUTOFMEMORY;
	SysFreeString(made);
	release_memory(list);
	return status;
}

static HRESULT write_style(object *self, const WCHAR *name, VARIANT *value)
{
	WCHAR property[64];
	BSTR text;
	HRESULT status;
	css_name(name, property, ARRAYSIZE(property));
	text = value->vt == VT_NULL ? SysAllocString(L"") : text_of(value);
	if (*text && takes_length(property) && !text[StrSpnW(text, L"-0123456789.")] && lstrcmpW(text, L"0")) {
		builder made = {0};
		add_text(&made, text);
		add_text(&made, L"px");
		SysFreeString(text);
		text = take_string(&made);
	}
	status = change_style(self, property, text);
	SysFreeString(text);
	return status;
}

static HRESULT get_css_text(object *self, VARIANT *out)
{
	WCHAR *const list = declarations_of(of(self));
	const HRESULT status = give_text(out, list);
	release_memory(list);
	return status;
}

static HRESULT put_css_text(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	const HRESULT status = put_declarations(of(self), text);
	SysFreeString(text);
	return status;
}

/* A place or size in pixels as a number. */
static HRESULT get_pixels(object *self, VARIANT *out, const WCHAR *property)
{
	WCHAR *const list = declarations_of(of(self)), *const value = style_value(list, property);
	give_number(out, value ? StrToIntW(value) : 0);
	release_memory(value);
	release_memory(list);
	return S_OK;
}

static HRESULT put_pixels(object *self, VARIANT *value, const WCHAR *property)
{
	WCHAR text[32];
	wsprintfW(text, L"%dpx", number_of(value, 0));
	return change_style(self, property, text);
}

#define PIXELS(name, property) \
	static HRESULT get_##name(object *self, VARIANT *out) { return get_pixels(self, out, property); } \
	static HRESULT put_##name(object *self, VARIANT *value) { return put_pixels(self, value, property); }
PIXELS(pixel_left, L"left")
PIXELS(pixel_top, L"top")
PIXELS(pixel_width, L"width")
PIXELS(pixel_height, L"height")
PIXELS(pixel_right, L"right")
PIXELS(pixel_bottom, L"bottom")

/* One word of text-decoration as a switch. */
static HRESULT get_decoration(object *self, VARIANT *out, const WCHAR *word)
{
	WCHAR *const list = declarations_of(of(self)), *const value = style_value(list, L"text-decoration");
	give_flag(out, value && StrStrIW(value, word));
	release_memory(value);
	release_memory(list);
	return S_OK;
}

static HRESULT put_decoration(object *self, VARIANT *value, const WCHAR *word)
{
	WCHAR *const list = declarations_of(of(self)), *const old = style_value(list, L"text-decoration"), *found = old ? StrStrIW(old, word) : NULL;
	builder made = {0};
	HRESULT status = S_OK;
	if (flag_of(value) != (found != NULL)) {
		if (found) {
			add_part(&made, old, (int)(found - old));
			add_text(&made, found + lstrlenW(word));
		} else {
			if (old && lstrcmpiW(old, L"none") && lstrcmpiW(word, L"none")) {
				add_text(&made, old);
				add_char(&made, ' ');
			}
			add_text(&made, word);
		}
		if (made.text)
			StrTrimW(made.text, L" ");
		status = change_style(self, L"text-decoration", made.text);
	}
	release_memory(made.text);
	release_memory(old);
	release_memory(list);
	return status;
}

#define DECORATION(name, word) \
	static HRESULT get_##name(object *self, VARIANT *out) { return get_decoration(self, out, word); } \
	static HRESULT put_##name(object *self, VARIANT *value) { return put_decoration(self, value, word); }
DECORATION(no_line, L"none")
DECORATION(underline, L"underline")
DECORATION(overline, L"overline")
DECORATION(line_through, L"line-through")
DECORATION(blink, L"blink")

static HRESULT get_style_attribute(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : SysAllocString(L"");
	const HRESULT status = object_read_name(self, name, out);
	SysFreeString(name);
	return status == DISP_E_UNKNOWNNAME ? read_style(self, L"", out) : status;
}

static HRESULT put_style_attribute(object *self, VARIANT *args, int count, VARIANT *out)
{
	BSTR name;
	HRESULT status;
	if (count < 2)
		return DISP_E_BADPARAMCOUNT;
	name = text_of(args);
	status = write_style(self, name, args + 1);
	SysFreeString(name);
	return status;
}

static HRESULT remove_style_attribute(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : SysAllocString(L"");
	WCHAR property[64], *list = declarations_of(of(self)), *old;
	css_name(name, property, ARRAYSIZE(property));
	old = style_value(list, property);
	give_flag(out, old != NULL);
	release_memory(old);
	release_memory(list);
	SysFreeString(name);
	return change_style(self, property, NULL);
}

static HRESULT style_to_string(object *self, VARIANT *args, int count, VARIANT *out) { return give_text(out, L"[object]"); }

/* A name of a property no interface lists, such as one with a dash. */
static BOOL find_style(object *self, const WCHAR *name, VARIANT *out)
{
	return SUCCEEDED(read_style(self, name, out)) && (out->vt != VT_BSTR || SysStringLen(out->bstrVal) || (VariantClear(out), FALSE));
}

static const member style_members[] = {
	{L"cssText", get_css_text, put_css_text},
	{L"pixelLeft", get_pixel_left, put_pixel_left},
	{L"pixelTop", get_pixel_top, put_pixel_top},
	{L"pixelWidth", get_pixel_width, put_pixel_width},
	{L"pixelHeight", get_pixel_height, put_pixel_height},
	{L"pixelRight", get_pixel_right, put_pixel_right},
	{L"pixelBottom", get_pixel_bottom, put_pixel_bottom},
	{L"posLeft", get_pixel_left, put_pixel_left},
	{L"posTop", get_pixel_top, put_pixel_top},
	{L"posWidth", get_pixel_width, put_pixel_width},
	{L"posHeight", get_pixel_height, put_pixel_height},
	{L"posRight", get_pixel_right, put_pixel_right},
	{L"posBottom", get_pixel_bottom, put_pixel_bottom},
	{L"textDecorationNone", get_no_line, put_no_line},
	{L"textDecorationUnderline", get_underline, put_underline},
	{L"textDecorationOverline", get_overline, put_overline},
	{L"textDecorationLineThrough", get_line_through, put_line_through},
	{L"textDecorationBlink", get_blink, put_blink},
	{L"getAttribute", .call = get_style_attribute},
	{L"setAttribute", .call = put_style_attribute},
	{L"removeAttribute", .call = remove_style_attribute},
	{L"toString", .call = style_to_string},
	{0}};
static const member *const style_tables[] = {style_members, NULL};
static const face *const style_faces[] = {&face_IHTMLStyle, &face_IHTMLStyle2, &face_IHTMLStyle3, &face_IHTMLStyle4, NULL};
static const face *const current_faces[] = {&face_IHTMLCurrentStyle, &face_IHTMLCurrentStyle2, &face_IHTMLCurrentStyle3, &face_IHTMLCurrentStyle4, NULL};
static const face *const rule_style_faces[] = {&face_IHTMLRuleStyle, &face_IHTMLRuleStyle2, &face_IHTMLRuleStyle3, &face_IHTMLRuleStyle4, NULL};
static class_info style_class = {style_faces, style_tables, destroy_style, find_style, .read_any = read_style, .write_any = write_style};
static class_info current_class = {current_faces, style_tables, destroy_style, find_style, .read_any = read_style, .write_any = write_style};
static class_info rule_style_class = {rule_style_faces, style_tables, destroy_style, find_style, .read_any = read_style, .write_any = write_style};

static HRESULT make_style(VARIANT *out, class_info *class, node *owner, int kind, int index)
{
	style *const made = object_create(class, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	object_add(&owner->base);
	made->owner = owner;
	made->kind = kind;
	made->index = index;
	return give_object(out, &made->base);
}

HRESULT give_style(VARIANT *out, node *element) { return make_style(out, &style_class, element, STYLE_OWN, 0); }
HRESULT give_current_style(VARIANT *out, node *element) { return make_style(out, &current_class, element, STYLE_CURRENT, 0); }

/* ---- rules as objects ---- */

static HRESULT rule_selector(object *self, VARIANT *out)
{
	WCHAR *const whole = sheet_text(of(self)->owner);
	rule found;
	out->vt = VT_BSTR;
	out->bstrVal = whole && find_rule(whole, of(self)->index, &found) ? SysAllocStringLen(whole + found.selector, found.selector_length) : NULL;
	release_memory(whole);
	return S_OK;
}

static HRESULT put_rule_selector(object *self, VARIANT *value)
{
	WCHAR *const whole = sheet_text(of(self)->owner);
	const BSTR text = text_of(value);
	rule found;
	builder made = {0};
	if (whole && find_rule(whole, of(self)->index, &found)) {
		add_part(&made, whole, found.selector);
		add_text(&made, text);
		add_text(&made, whole + found.selector + found.selector_length);
		put_sheet_text(of(self)->owner, made.text);
	}
	release_memory(made.text);
	release_memory(whole);
	SysFreeString(text);
	return S_OK;
}

static HRESULT rule_style(object *self, VARIANT *out) { return make_style(out, &rule_style_class, of(self)->owner, STYLE_RULE, of(self)->index); }
static HRESULT not_read_only(object *self, VARIANT *out) { return give_flag(out, FALSE); }

static const member rule_members[] = {
	{L"selectorText", rule_selector, put_rule_selector},
	{L"style", rule_style},
	{L"readOnly", not_read_only},
	{L"cssText", get_css_text, put_css_text},
	{0}};
static const face *const rule_faces[] = {&face_IHTMLStyleSheetRule, NULL};
static const member *const rule_tables[] = {rule_members, NULL};
static class_info rule_class = {rule_faces, rule_tables, destroy_style};

static int rule_count(const node *owner)
{
	WCHAR *const whole = sheet_text(owner);
	rule one;
	int at = 0, count = 0;
	while (whole && next_rule(whole, &at, &one))
		++count;
	release_memory(whole);
	return count;
}

static HRESULT rules_length(object *self, VARIANT *out) { return give_number(out, rule_count(of(self)->owner)); }

static HRESULT rules_item(object *self, VARIANT *args, int count, VARIANT *out)
{
	const int index = count ? number_of(args, -1) : -1;
	return index < 0 || index >= rule_count(of(self)->owner) ? E_INVALIDARG : make_style(out, &rule_class, of(self)->owner, STYLE_RULE, index);
}

static BOOL find_rule_item(object *self, const WCHAR *name, VARIANT *out)
{
	const int index = *name && !name[StrSpnW(name, L"0123456789")] ? StrToIntW(name) : -1;
	return index >= 0 && index < rule_count(of(self)->owner) && SUCCEEDED(make_style(out, &rule_class, of(self)->owner, STYLE_RULE, index));
}

static const member rules_members[] = {{L"length", rules_length}, {L"item", .call = rules_item}, {0}};
static const face *const rules_faces[] = {&face_IHTMLStyleSheetRulesCollection, NULL};
static const member *const rules_tables[] = {rules_members, NULL};
static class_info rules_class = {rules_faces, rules_tables, destroy_style, find_rule_item};

/* ---- sheets as objects ---- */

static HRESULT sheet_attribute(object *self, VARIANT *out, const WCHAR *name)
{
	const WCHAR *const value = attribute_of(of(self)->owner, name);
	return give_text(out, value ? value : L"");
}

static HRESULT put_sheet_attribute(object *self, VARIANT *value, const WCHAR *name)
{
	const BSTR text = text_of(value);
	set_attribute(of(self)->owner, name, text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT sheet_title(object *self, VARIANT *out) { return sheet_attribute(self, out, L"title"); }
static HRESULT put_sheet_title(object *self, VARIANT *value) { return put_sheet_attribute(self, value, L"title"); }
static HRESULT sheet_media(object *self, VARIANT *out) { return sheet_attribute(self, out, L"media"); }
static HRESULT put_sheet_media(object *self, VARIANT *value) { return put_sheet_attribute(self, value, L"media"); }
static HRESULT sheet_id(object *self, VARIANT *out) { return sheet_attribute(self, out, L"id"); }
static HRESULT sheet_type(object *self, VARIANT *out) { return give_text(out, L"text/css"); }
static HRESULT sheet_owner(object *self, VARIANT *out) { return give_node(out, of(self)->owner); }
static HRESULT no_object(object *self, VARIANT *out) { return give_object(out, NULL); }
static HRESULT sheet_disabled(object *self, VARIANT *out) { return give_flag(out, attribute_of(of(self)->owner, L"disabled") != NULL); }

static HRESULT put_sheet_disabled(object *self, VARIANT *value)
{
	if (flag_of(value))
		set_attribute(of(self)->owner, L"disabled", L"disabled");
	else
		drop_attribute(of(self)->owner, L"disabled");
	return S_OK;
}

static HRESULT put_sheet_address(object *self, VARIANT *value)
{
	node *const owner = of(self)->owner;
	release_memory(owner->value);
	owner->value = NULL;
	return put_sheet_attribute(self, value, L"href");
}

static HRESULT sheet_address(object *self, VARIANT *out) { return sheet_attribute(self, out, L"href"); }

static HRESULT get_sheet_text(object *self, VARIANT *out)
{
	WCHAR *const text = sheet_text(of(self)->owner);
	const HRESULT status = give_text(out, text);
	release_memory(text);
	return status;
}

static HRESULT set_sheet_text(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	put_sheet_text(of(self)->owner, text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT sheet_rules(object *self, VARIANT *out) { return make_style(out, &rules_class, of(self)->owner, STYLE_RULE, 0); }

/* Puts a rule in its place among those of a sheet; the place it got comes back. */
static HRESULT place_rule(object *self, const WCHAR *text, int index, VARIANT *out)
{
	WCHAR *const whole = sheet_text(of(self)->owner);
	const int count = rule_count(of(self)->owner);
	builder made = {0};
	rule found;
	if (!whole)
		return E_OUTOFMEMORY;
	if (index < 0 || index > count)
		index = count;
	if (index < count && find_rule(whole, index, &found)) {
		add_part(&made, whole, found.selector);
		add_text(&made, text);
		add_char(&made, '\n');
		add_text(&made, whole + found.selector);
	} else {
		add_text(&made, whole);
		add_char(&made, '\n');
		add_text(&made, text);
	}
	put_sheet_text(of(self)->owner, made.text);
	release_memory(made.text);
	release_memory(whole);
	return give_number(out, index);
}

static HRESULT sheet_add_rule(object *self, VARIANT *args, int count, VARIANT *out)
{
	BSTR selector, body;
	builder text = {0};
	HRESULT status;
	if (count < 2)
		return DISP_E_BADPARAMCOUNT;
	selector = text_of(args);
	body = text_of(args + 1);
	status = E_INVALIDARG;
	if (*selector) {
		add_text(&text, selector);
		add_text(&text, L" { ");
		add_text(&text, body);
		add_text(&text, L" }");
		status = place_rule(self, text.text, is_missing(args, count, 2) ? -1 : number_of(args + 2, -1), out);
	}
	release_memory(text.text);
	SysFreeString(selector);
	SysFreeString(body);
	return status;
}

static HRESULT sheet_insert_rule(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR text = count ? text_of(args) : SysAllocString(L"");
	const HRESULT status = place_rule(self, text, is_missing(args, count, 1) ? 0 : number_of(args + 1, 0), out);
	SysFreeString(text);
	return status;
}

static HRESULT sheet_remove_rule(object *self, VARIANT *args, int count, VARIANT *out)
{
	WCHAR *const whole = sheet_text(of(self)->owner);
	builder made = {0};
	rule found;
	const BOOL there = whole && find_rule(whole, count ? number_of(args, 0) : 0, &found);
	if (there) {
		add_part(&made, whole, found.selector);
		add_text(&made, whole + found.end);
		put_sheet_text(of(self)->owner, made.text ? made.text : L"");
	}
	release_memory(made.text);
	release_memory(whole);
	return there ? S_OK : E_INVALIDARG;
}

static HRESULT sheet_add_import(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR address = count ? text_of(args) : SysAllocString(L"");
	WCHAR *const whole = sheet_text(of(self)->owner);
	builder made = {0};
	add_text(&made, L"@import url(");
	add_text(&made, address);
	add_text(&made, L");\n");
	add_text(&made, whole);
	put_sheet_text(of(self)->owner, made.text);
	release_memory(made.text);
	release_memory(whole);
	SysFreeString(address);
	return give_number(out, 0);
}

static const member sheet_members[] = {
	{L"title", sheet_title, put_sheet_title},
	{L"media", sheet_media, put_sheet_media},
	{L"id", sheet_id},
	{L"type", sheet_type},
	{L"href", sheet_address, put_sheet_address},
	{L"disabled", sheet_disabled, put_sheet_disabled},
	{L"readOnly", not_read_only},
	{L"owningElement", sheet_owner},
	{L"ownerNode", sheet_owner},
	{L"parentStyleSheet", no_object},
	{L"cssText", get_sheet_text, set_sheet_text},
	{L"rules", sheet_rules},
	{L"cssRules", sheet_rules},
	{L"addRule", .call = sheet_add_rule},
	{L"insertRule", .call = sheet_insert_rule},
	{L"removeRule", .call = sheet_remove_rule},
	{L"deleteRule", .call = sheet_remove_rule},
	{L"addImport", .call = sheet_add_import},
	{0}};
static const face *const sheet_faces[] = {&face_IHTMLStyleSheet, &face_IHTMLStyleSheet4, NULL};
static const member *const sheet_tables[] = {sheet_members, NULL};
static class_info sheet_class = {sheet_faces, sheet_tables, destroy_style};

HRESULT give_sheet(VARIANT *out, node *owner) { return is_sheet(owner) ? make_style(out, &sheet_class, owner, STYLE_RULE, 0) : give_object(out, NULL); }

static node *sheet_at(document *page, int index)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base))
		if (is_sheet(one) && !index--)
			return one;
	return NULL;
}

static int sheet_count(document *page)
{
	node *one;
	int count = 0;
	for (one = &page->base; one; one = node_after(one, &page->base))
		count += is_sheet(one);
	return count;
}

static HRESULT sheets_length(object *self, VARIANT *out) { return give_number(out, sheet_count((document *)of(self)->owner)); }

static HRESULT sheets_item(object *self, VARIANT *args, int count, VARIANT *out)
{
	document *const page = (document *)of(self)->owner;
	node *one = NULL;
	if (count && args[0].vt == VT_BSTR)
		one = find_by_id(page, args[0].bstrVal, FALSE);
	else if (count)
		one = sheet_at(page, number_of(args, -1));
	return one && is_sheet(one) ? give_sheet(out, one) : E_INVALIDARG;
}

static BOOL find_sheet(object *self, const WCHAR *name, VARIANT *out)
{
	document *const page = (document *)of(self)->owner;
	node *const one = *name && !name[StrSpnW(name, L"0123456789")] ? sheet_at(page, StrToIntW(name)) : find_by_id(page, name, FALSE);
	return one && is_sheet(one) && SUCCEEDED(give_sheet(out, one));
}

static HRESULT sheets_enumerate(object *self, VARIANT *out)
{
	document *const page = (document *)of(self)->owner;
	const int count = sheet_count(page);
	VARIANT *const values = allocate((count + 1) * sizeof *values);
	int index;
	if (!values)
		return E_OUTOFMEMORY;
	for (index = 0; index < count; ++index)
		give_sheet(values + index, sheet_at(page, index));
	return give_enumerator(out, values, count);
}

static const member sheets_members[] = {
	{L"length", sheets_length},
	{L"item", .call = sheets_item},
	{L"_newEnum", sheets_enumerate},
	{0}};
static const face *const sheets_faces[] = {&face_IHTMLStyleSheetsCollection, NULL};
static const member *const sheets_tables[] = {sheets_members, NULL};
static class_info sheets_class = {sheets_faces, sheets_tables, destroy_style, find_sheet};

HRESULT give_sheets(VARIANT *out, document *page) { return make_style(out, &sheets_class, &page->base, STYLE_RULE, 0); }

HRESULT add_sheet(document *page, const WCHAR *address, int index, VARIANT *out)
{
	node *const before = index >= 0 ? sheet_at(page, index) : NULL;
	node *one, *parent = NULL, *made;
	for (one = &page->base; one && !parent; one = node_after(one, &page->base))
		if (is_tag(one, L"head"))
			parent = one;
	if (!parent)
		return E_FAIL;
	if (!(made = node_create(page, NODE_ELEMENT, address && *address ? L"link" : L"style")))
		return E_OUTOFMEMORY;
	if (address && *address) {
		set_attribute(made, L"rel", L"stylesheet");
		set_attribute(made, L"href", address);
	}
	node_insert(before ? before->parent : parent, made, before);
	object_drop(&made->base);
	return give_sheet(out, made);
}
