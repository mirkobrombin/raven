/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: lists of nodes. A list by a rule looks at the page each time it is asked; one of given nodes stays as it is. */
#include "page.h"

typedef struct {
	object base;
	node *top;
	matches test;
	WCHAR *what;
	BOOL deep;
	/* Given nodes, or attributes by the names they have. */
	node **nodes;
	int count;
} collection;

static collection *of(object *self) { return (collection *)self; }

static void destroy_collection(object *self)
{
	collection *const list = of(self);
	int index;
	for (index = 0; index < list->count; ++index)
		object_drop(&list->nodes[index]->base);
	release_memory(list->nodes);
	release_memory(list->what);
	if (list->top)
		object_drop(&list->top->base);
}

node *collection_item(object *self, int index)
{
	const collection *const list = of(self);
	node *one;
	if (index < 0)
		return NULL;
	if (!list->test)
		return index < list->count ? list->nodes[index] : NULL;
	for (one = list->top->first; one; one = list->deep ? node_after(one, list->top) : one->next)
		if (list->test(one, list->what) && !index--)
			return one;
	return NULL;
}

int collection_length(object *self)
{
	const collection *const list = of(self);
	node *one;
	int count = 0;
	if (!list->test)
		return list->count;
	for (one = list->top->first; one; one = list->deep ? node_after(one, list->top) : one->next)
		count += list->test(one, list->what) != 0;
	return count;
}

static HRESULT get_length(object *self, VARIANT *out) { return give_number(out, collection_length(self)); }
static HRESULT put_length(object *self, VARIANT *value) { return S_OK; }

static BOOL is_called(const node *one, const WCHAR *name)
{
	const WCHAR *own;
	if (one->type != NODE_ELEMENT)
		return FALSE;
	return ((own = attribute_of(one, L"id")) && !lstrcmpiW(own, name)) || ((own = attribute_of(one, L"name")) && !lstrcmpiW(own, name));
}

/* The one node of a name, or a list of all of that name. */
static BOOL find_called(object *self, const WCHAR *name, int which, VARIANT *out)
{
	const int length = collection_length(self);
	node **const found = allocate((length + 1) * sizeof *found);
	int index, count = 0;
	if (!found)
		return FALSE;
	for (index = 0; index < length; ++index) {
		node *const one = collection_item(self, index);
		if (one && is_called(one, name))
			found[count++] = one;
	}
	if (which >= 0)
		give_node(out, which < count ? found[which] : NULL);
	else if (count == 1)
		give_node(out, found[0]);
	else if (count)
		give_nodes(out, found, count);
	release_memory(found);
	return count != 0;
}

static BOOL find_item(object *self, const WCHAR *name, VARIANT *out)
{
	if (*name && !name[StrSpnW(name, L"0123456789")]) {
		node *const one = collection_item(self, StrToIntW(name));
		return one && SUCCEEDED(give_node(out, one));
	}
	return find_called(self, name, -1, out);
}

static HRESULT get_item(object *self, VARIANT *args, int count, VARIANT *out)
{
	out->vt = VT_NULL;
	if (is_missing(args, count, 0))
		return give_shared(out, self);
	if (args[0].vt == VT_BSTR) {
		if (args[0].bstrVal && !find_item(self, args[0].bstrVal, out))
			out->vt = VT_NULL;
		else if (!is_missing(args, count, 1)) {
			VariantClear(out);
			find_called(self, args[0].bstrVal, number_of(args + 1, 0), out);
		}
		return S_OK;
	}
	return number_of(args, 0) < 0 ? E_INVALIDARG : give_node(out, collection_item(self, number_of(args, 0)));
}

static HRESULT get_named(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : SysAllocString(L"");
	if (!find_called(self, name, 0, out))
		give_object(out, NULL);
	SysFreeString(name);
	return S_OK;
}

static HRESULT get_tags(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : SysAllocString(L"");
	const int length = collection_length(self);
	node **const found = allocate((length + 1) * sizeof *found);
	int index, got = 0;
	HRESULT status = E_OUTOFMEMORY;
	for (index = 0; found && index < length; ++index) {
		node *const one = collection_item(self, index);
		if (one && match_tag(one, name))
			found[got++] = one;
	}
	if (found)
		status = give_nodes(out, found, got);
	release_memory(found);
	SysFreeString(name);
	return status;
}

static HRESULT enumerate(object *self, VARIANT *out)
{
	const int length = collection_length(self);
	VARIANT *const values = allocate((length + 1) * sizeof *values);
	int index;
	if (!values)
		return E_OUTOFMEMORY;
	for (index = 0; index < length; ++index)
		give_node(values + index, collection_item(self, index));
	return give_enumerator(out, values, length);
}

static HRESULT list_to_string(object *self, VARIANT *args, int count, VARIANT *out) { return give_text(out, L"[object]"); }

static const member collection_members[] = {
	{L"length", get_length, put_length},
	{L"item", .call = get_item},
	{L"namedItem", .call = get_named},
	{L"tags", .call = get_tags},
	{L"_newEnum", enumerate},
	{L"toString", .call = list_to_string},
	{0}};
static const member *const collection_tables[] = {collection_members, NULL};
static const face *const collection_faces[] = {&face_IHTMLElementCollection, &face_IHTMLElementCollection3, NULL};
static const face *const children_faces[] = {&face_IHTMLDOMChildrenCollection, NULL};
static class_info collection_class = {collection_faces, collection_tables, destroy_collection, find_item};
static class_info children_class = {children_faces, collection_tables, destroy_collection, find_item};

static HRESULT give_list(VARIANT *out, class_info *kind, node *top, matches test, const WCHAR *what, BOOL deep)
{
	collection *const made = object_create(kind, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	object_add(&top->base);
	made->top = top;
	made->test = test;
	made->what = copy_text(what);
	made->deep = deep;
	return give_object(out, &made->base);
}

HRESULT give_matches(VARIANT *out, node *top, matches test, const WCHAR *what, BOOL deep)
{
	return give_list(out, &collection_class, top, test, what, deep);
}

static BOOL match_any(const node *one, const WCHAR *what) { return one->type != NODE_DOCUMENT_TYPE; }

HRESULT give_children(VARIANT *out, node *top) { return give_list(out, &children_class, top, match_any, NULL, FALSE); }

HRESULT give_nodes(VARIANT *out, node **nodes, int count)
{
	collection *const made = object_create(&collection_class, sizeof *made);
	int index;
	if (!made)
		return E_OUTOFMEMORY;
	if (count && !(made->nodes = allocate(count * sizeof *nodes))) {
		object_drop(&made->base);
		return E_OUTOFMEMORY;
	}
	for (index = 0; index < count; ++index)
		object_add(&(made->nodes[index] = nodes[index])->base);
	made->count = count;
	return give_object(out, &made->base);
}

/* ---- attributes as objects ---- */

typedef struct {
	object base;
	node *owner;
	WCHAR *name;
} attribute_object;

static void destroy_attribute(object *self)
{
	attribute_object *const one = (attribute_object *)self;
	release_memory(one->name);
	if (one->owner)
		object_drop(&one->owner->base);
}

static HRESULT attribute_name(object *self, VARIANT *out) { return give_text(out, ((attribute_object *)self)->name); }

static HRESULT attribute_value(object *self, VARIANT *out)
{
	const attribute_object *const one = (attribute_object *)self;
	const WCHAR *const value = one->owner ? attribute_of(one->owner, one->name) : NULL;
	return give_text(out, value ? value : L"");
}

static HRESULT put_attribute_value(object *self, VARIANT *value)
{
	const attribute_object *const one = (attribute_object *)self;
	const BSTR text = text_of(value);
	if (one->owner)
		set_attribute(one->owner, one->name, text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT attribute_there(object *self, VARIANT *out)
{
	const attribute_object *const one = (attribute_object *)self;
	return give_flag(out, one->owner && attribute_of(one->owner, one->name));
}

static HRESULT attribute_type(object *self, VARIANT *out) { return give_number(out, NODE_ATTRIBUTE); }

static const member attribute_members[] = {
	{L"nodeName", attribute_name},
	{L"name", attribute_name},
	{L"nodeValue", attribute_value, put_attribute_value},
	{L"value", attribute_value, put_attribute_value},
	{L"specified", attribute_there},
	{L"nodeType", attribute_type},
	{0}};
static const face *const attribute_faces[] = {&face_IHTMLDOMAttribute, &face_IHTMLDOMAttribute2, NULL};
static const member *const attribute_tables[] = {attribute_members, NULL};
class_info attribute_class = {attribute_faces, attribute_tables, destroy_attribute};

static HRESULT give_attribute(VARIANT *out, node *owner, const WCHAR *name)
{
	attribute_object *const made = object_create(&attribute_class, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	object_add(&owner->base);
	made->owner = owner;
	made->name = copy_text(name);
	return give_object(out, &made->base);
}

static HRESULT attributes_length(object *self, VARIANT *out) { return give_number(out, of(self)->top->attribute_count); }

static HRESULT attributes_item(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const owner = of(self)->top;
	if (is_missing(args, count, 0))
		return E_INVALIDARG;
	if (args[0].vt == VT_BSTR) {
		const WCHAR *const name = args[0].bstrVal ? args[0].bstrVal : L"";
		return attribute_of(owner, name) ? give_attribute(out, owner, name) : give_object(out, NULL);
	} else {
		const int index = number_of(args, -1);
		return index >= 0 && index < owner->attribute_count ? give_attribute(out, owner, owner->attributes[index].name) : E_INVALIDARG;
	}
}

static BOOL find_attribute_item(object *self, const WCHAR *name, VARIANT *out)
{
	node *const owner = of(self)->top;
	if (*name && !name[StrSpnW(name, L"0123456789")]) {
		const int index = StrToIntW(name);
		return index < owner->attribute_count && SUCCEEDED(give_attribute(out, owner, owner->attributes[index].name));
	}
	return attribute_of(owner, name) && SUCCEEDED(give_attribute(out, owner, name));
}

static HRESULT attributes_enumerate(object *self, VARIANT *out)
{
	node *const owner = of(self)->top;
	VARIANT *const values = allocate((owner->attribute_count + 1) * sizeof *values);
	int index;
	if (!values)
		return E_OUTOFMEMORY;
	for (index = 0; index < owner->attribute_count; ++index)
		give_attribute(values + index, owner, owner->attributes[index].name);
	return give_enumerator(out, values, owner->attribute_count);
}

static const member attributes_members[] = {
	{L"length", attributes_length},
	{L"item", .call = attributes_item},
	{L"getNamedItem", .call = attributes_item},
	{L"_newEnum", attributes_enumerate},
	{0}};
static const face *const attributes_faces[] = {&face_IHTMLAttributeCollection, &face_IHTMLAttributeCollection2, NULL};
static const member *const attributes_tables[] = {attributes_members, NULL};
static class_info attributes_class = {attributes_faces, attributes_tables, destroy_collection, find_attribute_item};

HRESULT give_attributes(VARIANT *out, node *element) { return give_list(out, &attributes_class, element, NULL, NULL, FALSE); }

/* ---- one after the other ---- */

typedef struct {
	IEnumVARIANT methods;
	LONG references;
	VARIANT *values;
	int count, next;
} enumerator;

static HRESULT WINAPI enum_QueryInterface(IEnumVARIANT *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IEnumVARIANT) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumVARIANT_AddRef(face);
	return S_OK;
}

static ULONG WINAPI enum_AddRef(IEnumVARIANT *face) { return InterlockedIncrement(&((enumerator *)face)->references); }

static ULONG WINAPI enum_Release(IEnumVARIANT *face)
{
	enumerator *const self = (enumerator *)face;
	const ULONG left = InterlockedDecrement(&self->references);
	int index;
	if (left)
		return left;
	for (index = 0; index < self->count; ++index)
		VariantClear(self->values + index);
	release_memory(self->values);
	release_memory(self);
	InterlockedDecrement(&objects);
	return 0;
}

static HRESULT WINAPI enum_Next(IEnumVARIANT *face, ULONG wanted, VARIANT *out, ULONG *got)
{
	enumerator *const self = (enumerator *)face;
	ULONG done = 0;
	for (; done < wanted && self->next < self->count; ++done) {
		VariantInit(out + done);
		VariantCopy(out + done, self->values + self->next++);
	}
	if (got)
		*got = done;
	return done == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI enum_Skip(IEnumVARIANT *face, ULONG count)
{
	enumerator *const self = (enumerator *)face;
	const int left = self->count - self->next;
	self->next += (int)count < left ? (int)count : left;
	return (int)count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI enum_Reset(IEnumVARIANT *face)
{
	((enumerator *)face)->next = 0;
	return S_OK;
}

static HRESULT WINAPI enum_Clone(IEnumVARIANT *face, IEnumVARIANT **out)
{
	const enumerator *const self = (enumerator *)face;
	VARIANT *const values = allocate((self->count + 1) * sizeof *values), made;
	int index;
	HRESULT status;
	*out = NULL;
	if (!values)
		return E_OUTOFMEMORY;
	for (index = 0; index < self->count; ++index)
		VariantCopy(values + index, self->values + index);
	if (SUCCEEDED(status = give_enumerator(&made, values, self->count))) {
		*out = (IEnumVARIANT *)made.punkVal;
		((enumerator *)*out)->next = self->next;
	}
	return status;
}

static IEnumVARIANTVtbl enum_methods = {enum_QueryInterface, enum_AddRef, enum_Release, enum_Next, enum_Skip, enum_Reset, enum_Clone};

HRESULT give_enumerator(VARIANT *out, VARIANT *values, int count)
{
	enumerator *const made = allocate(sizeof *made);
	if (!made) {
		release_memory(values);
		return E_OUTOFMEMORY;
	}
	made->methods.lpVtbl = &enum_methods;
	made->references = 1;
	made->values = values;
	made->count = count;
	InterlockedIncrement(&objects);
	out->vt = VT_UNKNOWN;
	out->punkVal = (IUnknown *)&made->methods;
	return S_OK;
}

/* ---- rules ---- */

BOOL match_tag(const node *one, const WCHAR *what) { return is_tag(one, what); }
BOOL match_all(const node *one, const WCHAR *what) { return one->type == NODE_ELEMENT || one->type == NODE_COMMENT; }

/* Whether a list of words, set apart by white space, has a word. */
static BOOL has_word(const WCHAR *list, const WCHAR *word, int length)
{
	while (list && *list) {
		int own;
		list += StrSpnW(list, L" \t\r\n\f");
		own = StrCSpnW(list, L" \t\r\n\f");
		if (own == length && !StrCmpNW(list, word, length))
			return TRUE;
		list += own;
	}
	return FALSE;
}

BOOL match_class(const node *one, const WCHAR *what)
{
	const WCHAR *const own = one->type == NODE_ELEMENT ? attribute_of(one, L"class") : NULL;
	if (!own || !what[StrSpnW(what, L" \t\r\n\f")])
		return FALSE;
	while (*(what += StrSpnW(what, L" \t\r\n\f"))) {
		const int length = StrCSpnW(what, L" \t\r\n\f");
		if (!has_word(own, what, length))
			return FALSE;
		what += length;
	}
	return TRUE;
}

static int name_length(const WCHAR *text)
{
	int length = 0;
	while (IsCharAlphaNumericW(text[length]) || text[length] == '-' || text[length] == '_' || text[length] > 0x7f)
		++length;
	return length;
}

static BOOL same_part(const WCHAR *own, const WCHAR *part, int length) { return own && lstrlenW(own) == length && !StrCmpNW(own, part, length); }

/* [name], [name=value] and its kin: the text of the brackets without them. */
static BOOL has_attribute(const node *one, const WCHAR *text, int length)
{
	WCHAR *const own = copy_part(text, length), *value, *name;
	const WCHAR *is;
	BOOL found = FALSE;
	WCHAR kind = 0;
	if (!own)
		return FALSE;
	name = own + StrSpnW(own, L" ");
	if ((value = StrChrW(name, '='))) {
		if (value > name && StrChrW(L"~|^$*", value[-1])) {
			kind = value[-1];
			value[-1] = 0;
		}
		*value++ = 0;
		value += StrSpnW(value, L" ");
		StrTrimW(value, L" ");
		if (*value == '"' || *value == '\'')
			StrTrimW(value, *value == '"' ? L"\"" : L"'");
	}
	StrTrimW(name, L" ");
	is = attribute_of(one, name);
	if (is && !value)
		found = TRUE;
	else if (is) {
		const int whole = lstrlenW(is), part = lstrlenW(value);
		switch (kind) {
		case '~': found = has_word(is, value, part); break;
		case '|': found = !StrCmpNW(is, value, part) && (!is[part] || is[part] == '-'); break;
		case '^': found = part && !StrCmpNW(is, value, part); break;
		case '$': found = part && part <= whole && !lstrcmpW(is + whole - part, value); break;
		case '*': found = part && StrStrW(is, value); break;
		default: found = !lstrcmpW(is, value); break;
		}
	}
	release_memory(own);
	return found;
}

static const node *before_element(const node *one)
{
	for (one = one->previous; one && one->type != NODE_ELEMENT; one = one->previous)
		;
	return one;
}

static BOOL has_state(const node *one, const WCHAR *name, int length)
{
	const node *next;
	if (length == 11 && !StrCmpNIW(name, L"first-child", 11))
		return !before_element(one);
	if (length == 10 && !StrCmpNIW(name, L"last-child", 10)) {
		for (next = one->next; next && next->type != NODE_ELEMENT; next = next->next)
			;
		return !next;
	}
	if (length == 7 && !StrCmpNIW(name, L"checked", 7))
		return field_checked((node *)one);
	if (length == 8 && !StrCmpNIW(name, L"disabled", 8))
		return is_disabled(one);
	if (length == 5 && !StrCmpNIW(name, L"empty", 5))
		return !one->first;
	return FALSE;
}

/* Whether an element fits simple selectors that stand together, such as a.new[href]. */
static BOOL fits(const node *one, const WCHAR *text, const WCHAR *end)
{
	while (text < end) {
		const WCHAR kind = *text;
		int length;
		if (kind == '*') {
			++text;
			continue;
		}
		if (kind == '[') {
			const WCHAR *const close = StrChrW(text, ']');
			if (!close || close > end || !has_attribute(one, text + 1, (int)(close - text - 1)))
				return FALSE;
			text = close + 1;
			continue;
		}
		if (kind == '#' || kind == '.' || kind == ':')
			++text;
		length = name_length(text);
		if (!length)
			return FALSE;
		if (kind == '#' ? !same_part(attribute_of(one, L"id"), text, length) : kind == '.' ? !has_word(attribute_of(one, L"class"), text, length)
			: kind == ':' ? !has_state(one, text, length) : lstrlenW(one->text) != length || StrCmpNIW(one->text, text, length))
			return FALSE;
		text += length;
	}
	return TRUE;
}

/* Reads a selector from its end: the last part is the element's own. */
static BOOL fits_chain(const node *one, const WCHAR *from, const WCHAR *end)
{
	const WCHAR *start;
	WCHAR join = 0;
	int inside = 0;
	while (end > from && StrChrW(L" \t\r\n", end[-1]))
		--end;
	for (start = end; start > from; --start) {
		if (start[-1] == ']')
			++inside;
		else if (start[-1] == '[')
			--inside;
		else if (!inside && StrChrW(L" \t\r\n>+~", start[-1]))
			break;
	}
	if (start == end || one->type != NODE_ELEMENT || !fits(one, start, end))
		return FALSE;
	for (end = start; end > from && StrChrW(L" \t\r\n>+~", end[-1]); --end)
		if (StrChrW(L">+~", end[-1]))
			join = end[-1];
	if (end == from)
		return !join;
	if (join == '>')
		return one->parent && fits_chain(one->parent, from, end);
	if (join == '+')
		return before_element(one) && fits_chain(before_element(one), from, end);
	for (one = join ? before_element(one) : one->parent; one; one = join ? before_element(one) : one->parent)
		if (fits_chain(one, from, end))
			return TRUE;
	return FALSE;
}

BOOL match_selector(const node *one, const WCHAR *what)
{
	while (*what) {
		int length = 0, inside = 0;
		what += StrSpnW(what, L" \t\r\n");
		for (; what[length] && (inside || what[length] != ','); ++length)
			inside += what[length] == '[' ? 1 : what[length] == ']' ? -1 : 0;
		if (length && fits_chain(one, what, what + length))
			return TRUE;
		what += length + (what[length] == ',');
	}
	return FALSE;
}
