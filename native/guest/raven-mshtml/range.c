/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: ranges of text and the selection. A range is counted in the characters of the texts under one node, or of what a field
 * holds; it follows no change that others make to the page. */
#include "page.h"

typedef struct {
	object base;
	node *top;
	int start, end;
} range;

static range *of(object *self) { return (range *)self; }

static void destroy_range(object *self) { object_drop(&of(self)->top->base); }

static BOOL is_field(const node *top)
{
	return is_tag(top, L"textarea") || (is_tag(top, L"input") && (!lstrcmpW(input_type(top), L"text") || !lstrcmpW(input_type(top), L"password")));
}

/* Texts that no reader sees do not count. */
static BOOL counts(const node *one)
{
	return one->type == NODE_TEXT && !is_tag(one->parent, L"script") && !is_tag(one->parent, L"style") && !is_tag(one->parent, L"title");
}

static WCHAR *whole_text(const range *self)
{
	builder text = {0};
	const node *one;
	if (is_field(self->top))
		return field_value(self->top);
	for (one = self->top; one; one = node_after((node *)one, self->top))
		if (counts(one))
			add_text(&text, one->text);
	return text.text ? text.text : copy_text(L"");
}

static int whole_length(const range *self)
{
	WCHAR *const text = whole_text(self);
	const int length = lstrlenW(text ? text : L"");
	release_memory(text);
	return length;
}

/* The text node a place lies in, with the place within it. At the border of two it is the end of the first, or the beginning of the second. */
static node *node_at(const range *self, int place, BOOL second, int *within)
{
	node *one, *last = NULL;
	for (one = self->top; one; one = node_after(one, self->top)) {
		int length;
		if (!counts(one))
			continue;
		length = lstrlenW(one->text);
		if (place < length || (place == length && !second)) {
			*within = place;
			return one;
		}
		place -= length;
		last = one;
	}
	*within = last ? lstrlenW(last->text) : 0;
	return last;
}

/* Where a node's own text begins, or -1 when it is not under the range's node. */
static int place_of(const range *self, const node *inner)
{
	const node *one;
	int place = 0;
	for (one = self->top; one; one = node_after((node *)one, self->top)) {
		if (one == inner)
			return place;
		if (counts(one))
			place += lstrlenW(one->text);
	}
	return -1;
}

static HRESULT give_part(VARIANT *out, node *top, int start, int end);

static void write_node_text(node *one, const WCHAR *text)
{
	WCHAR *const own = copy_text(text);
	if (!own)
		return;
	release_memory(one->text);
	one->text = own;
	page_changed(one->page);
}

/* Takes the text of the range out of its nodes. */
static void cut(range *self)
{
	int at = 0;
	node *one;
	for (one = self->top; one; one = node_after(one, self->top)) {
		int length, from, to;
		if (!counts(one))
			continue;
		length = lstrlenW(one->text);
		from = max(self->start - at, 0);
		to = min(self->end - at, length);
		at += length;
		if (from < to) {
			builder text = {0};
			add_part(&text, one->text, from);
			add_text(&text, one->text + to);
			write_node_text(one, text.text ? text.text : L"");
			release_memory(text.text);
		}
	}
	self->end = self->start;
}

static HRESULT get_text(object *self, VARIANT *out)
{
	WCHAR *const text = whole_text(of(self));
	const int length = lstrlenW(text ? text : L""), start = min(of(self)->start, length), end = min(of(self)->end, length);
	out->vt = VT_BSTR;
	out->bstrVal = SysAllocStringLen(text ? text + start : L"", end - start);
	release_memory(text);
	return S_OK;
}

static HRESULT put_text(object *self, VARIANT *value)
{
	range *const own = of(self);
	const BSTR given = text_of(value);
	if (is_field(own->top)) {
		WCHAR *const text = whole_text(own);
		builder made = {0};
		add_part(&made, text, own->start);
		add_text(&made, given);
		add_text(&made, text + own->end);
		set_field_value(own->top, made.text ? made.text : L"");
		release_memory(made.text);
		release_memory(text);
	} else {
		int within;
		node *at;
		cut(own);
		if ((at = node_at(own, own->start, FALSE, &within))) {
			builder made = {0};
			add_part(&made, at->text, within);
			add_text(&made, given);
			add_text(&made, at->text + within);
			write_node_text(at, made.text ? made.text : L"");
			release_memory(made.text);
		} else if ((at = node_create(own->top->page, NODE_TEXT, given))) {
			node_insert(own->top->type == NODE_DOCUMENT && own->top->last ? own->top->last : own->top, at, NULL);
			object_drop(&at->base);
		}
	}
	own->end = own->start + SysStringLen(given);
	SysFreeString(given);
	return S_OK;
}

static HRESULT get_markup(object *self, VARIANT *out)
{
	const range *const own = of(self);
	builder text = {0};
	if (own->start <= 0 && own->end >= whole_length(own) && !is_field(own->top)) {
		write_markup(own->top, FALSE, &text);
	} else {
		VARIANT plain;
		const WCHAR *at;
		get_text(self, &plain);
		for (at = plain.bstrVal; *at; ++at)
			if (*at == '<')
				add_text(&text, L"&lt;");
			else if (*at == '>')
				add_text(&text, L"&gt;");
			else if (*at == '&')
				add_text(&text, L"&amp;");
			else
				add_char(&text, *at);
		VariantClear(&plain);
	}
	out->vt = VT_BSTR;
	out->bstrVal = take_string(&text);
	return S_OK;
}

static HRESULT paste_markup(object *self, VARIANT *args, int count, VARIANT *out)
{
	range *const own = of(self);
	const BSTR given = count ? text_of(args) : SysAllocString(L"");
	node *at, *rest;
	int within, before;
	if (is_field(own->top)) {
		SysFreeString(given);
		return E_FAIL;
	}
	cut(own);
	before = whole_length(own);
	if (!(at = node_at(own, own->start, FALSE, &within))) {
		parse_into(own->top, NULL, given, FALSE);
	} else {
		/* What follows the place becomes a node of its own, and the markup goes between the two. */
		if ((rest = node_create(at->page, NODE_TEXT, at->text + within))) {
			WCHAR *const first = copy_part(at->text, within);
			node_insert(at->parent, rest, at->next);
			write_node_text(at, first ? first : L"");
			release_memory(first);
			parse_into(rest->parent, rest, given, FALSE);
			object_drop(&rest->base);
		}
	}
	own->start = own->end = own->start + whole_length(own) - before;
	SysFreeString(given);
	return S_OK;
}

static HRESULT get_parent(object *self, VARIANT *args, int count, VARIANT *out)
{
	const range *const own = of(self);
	int within;
	node *const first = is_field(own->top) ? NULL : node_at(own, own->start, TRUE, &within), *const last = first ? node_at(own, own->end, FALSE, &within) : NULL;
	node *one = first ? first->parent : own->top;
	/* The innermost element that holds both ends. */
	while (one && last && own->end > own->start && !node_within(last, one))
		one = one->parent;
	while (one && one->type == NODE_DOCUMENT)
		one = one->last;
	return give_node(out, one);
}

static HRESULT copy_range(object *self, VARIANT *args, int count, VARIANT *out)
{
	return give_part(out, of(self)->top, of(self)->start, of(self)->end);
}

static const range *range_of(const VARIANT *args, int count, int index);

static HRESULT collapse(object *self, VARIANT *args, int count, VARIANT *out)
{
	if (is_missing(args, count, 0) || flag_of(args))
		of(self)->end = of(self)->start;
	else
		of(self)->start = of(self)->end;
	return S_OK;
}

static BOOL is_letter(WCHAR one) { return IsCharAlphaNumericW(one) || one == '_' || one == '\''; }

/* The next border of a unit from a place, in either direction. */
static int step(const WCHAR *text, int length, int at, const WCHAR *unit, BOOL back)
{
	if (!lstrcmpiW(unit, L"character"))
		return back ? max(at - 1, 0) : min(at + 1, length);
	if (!lstrcmpiW(unit, L"word")) {
		/* A word goes with the blanks after it. */
		if (back) {
			while (at > 0 && !is_letter(text[at - 1]))
				--at;
			while (at > 0 && is_letter(text[at - 1]))
				--at;
			return at;
		}
		while (at < length && is_letter(text[at]))
			++at;
		while (at < length && !is_letter(text[at]))
			++at;
		return at;
	}
	if (!lstrcmpiW(unit, L"sentence")) {
		if (back) {
			at -= at > 0;
			while (at > 0 && !StrChrW(L".?!\n", text[at - 1]))
				--at;
			return at;
		}
		while (at < length && !StrChrW(L".?!\n", text[at]))
			++at;
		return min(at + 1, length);
	}
	return back ? 0 : length;
}

static HRESULT move(object *self, VARIANT *args, int count, VARIANT *out, BOOL first, BOOL last)
{
	range *const own = of(self);
	const BSTR unit = count ? text_of(args) : SysAllocString(L"character");
	const int steps = is_missing(args, count, 1) ? 1 : number_of(args + 1, 1);
	WCHAR *const text = whole_text(own);
	const int length = lstrlenW(text ? text : L"");
	int at = first ? own->start : own->end, moved = 0;
	while (text && moved != steps) {
		const int next = step(text, length, at, unit, steps < 0);
		if (next == at)
			break;
		at = next;
		moved += steps < 0 ? -1 : 1;
	}
	if (first)
		own->start = at;
	if (last)
		own->end = at;
	if (own->start > own->end) {
		if (first)
			own->end = own->start;
		else
			own->start = own->end;
	}
	release_memory(text);
	SysFreeString(unit);
	return give_number(out, moved);
}

static HRESULT move_both(object *self, VARIANT *args, int count, VARIANT *out)
{
	/* It moves as a point: from its beginning. */
	return move(self, args, count, out, TRUE, TRUE);
}

static HRESULT move_start(object *self, VARIANT *args, int count, VARIANT *out) { return move(self, args, count, out, TRUE, FALSE); }
static HRESULT move_end(object *self, VARIANT *args, int count, VARIANT *out) { return move(self, args, count, out, FALSE, TRUE); }

static HRESULT expand(object *self, VARIANT *args, int count, VARIANT *out)
{
	range *const own = of(self);
	const BSTR unit = count ? text_of(args) : SysAllocString(L"character");
	WCHAR *const text = whole_text(own);
	const int length = lstrlenW(text ? text : L""), start = own->start, end = own->end;
	if (text) {
		const int before = step(text, length, own->start, unit, TRUE);
		/* Already at a border when a step forward from the one before comes back here. */
		if (step(text, length, before, unit, FALSE) > own->start || !lstrcmpiW(unit, L"textedit"))
			own->start = before;
		if (own->end <= own->start || (end == start && own->end < length))
			own->end = step(text, length, own->start, unit, FALSE);
		else if (!lstrcmpiW(unit, L"textedit"))
			own->end = length;
	}
	release_memory(text);
	SysFreeString(unit);
	return give_flag(out, own->start != start || own->end != end);
}

static HRESULT move_to_element(object *self, VARIANT *args, int count, VARIANT *out)
{
	range *const own = of(self);
	node *const element = count ? node_of(args) : NULL;
	const int place = element ? place_of(own, element) : -1;
	const range inner = {{0}, element};
	if (place < 0)
		return E_INVALIDARG;
	own->start = place;
	own->end = place + whole_length(&inner);
	return S_OK;
}

static HRESULT move_to_point(object *self, VARIANT *args, int count, VARIANT *out)
{
	range *const own = of(self);
	node *const element = count > 1 ? element_at(own->top->page, number_of(args, 0), number_of(args + 1, 0)) : NULL;
	const int place = element ? place_of(own, element) : -1;
	if (place < 0)
		return E_INVALIDARG;
	own->start = own->end = place;
	return S_OK;
}

static HRESULT within(object *self, VARIANT *args, int count, VARIANT *out)
{
	const range *const other = range_of(args, count, 0);
	return give_flag(out, other && other->top == of(self)->top && other->start >= of(self)->start && other->end <= of(self)->end);
}

static HRESULT equals(object *self, VARIANT *args, int count, VARIANT *out)
{
	const range *const other = range_of(args, count, 0);
	return give_flag(out, other && other->top == of(self)->top && other->start == of(self)->start && other->end == of(self)->end);
}

/* "StartToEnd" names this range's end first and then the other's. */
static HRESULT set_end_point(object *self, VARIANT *args, int count, VARIANT *out)
{
	range *const own = of(self);
	const BSTR how = count ? text_of(args) : NULL;
	const range *const other = range_of(args, count, 1);
	HRESULT status = E_INVALIDARG;
	if (how && other && other->top == own->top && StrStrIW(how, L"To")) {
		const int place = !StrCmpNIW(StrStrIW(how, L"To") + 2, L"Start", 5) ? other->start : other->end;
		if (!StrCmpNIW(how, L"Start", 5)) {
			own->start = place;
			own->end = max(own->end, place);
		} else {
			own->end = place;
			own->start = min(own->start, place);
		}
		status = S_OK;
	}
	SysFreeString(how);
	return status;
}

static HRESULT compare_end_points(object *self, VARIANT *args, int count, VARIANT *out)
{
	const range *const own = of(self), *const other = range_of(args, count, 1);
	const BSTR how = count ? text_of(args) : NULL;
	HRESULT status = E_INVALIDARG;
	if (how && other && other->top == own->top && StrStrIW(how, L"To")) {
		const int mine = !StrCmpNIW(how, L"Start", 5) ? own->start : own->end;
		const int its = !StrCmpNIW(StrStrIW(how, L"To") + 2, L"Start", 5) ? other->start : other->end;
		status = give_number(out, mine < its ? -1 : mine > its);
	}
	SysFreeString(how);
	return status;
}

/* Bits of what to look for: backwards, whole words and the same capitals. */
enum { FIND_BACK = 1, FIND_WORDS = 2, FIND_CASE = 4 };

static HRESULT find_text(object *self, VARIANT *args, int count, VARIANT *out)
{
	range *const own = of(self);
	const BSTR what = count ? text_of(args) : NULL;
	const int reach = is_missing(args, count, 1) ? 0 : number_of(args + 1, 0), how = is_missing(args, count, 2) ? 0 : number_of(args + 2, 0);
	const int length = SysStringLen(what);
	WCHAR *const text = whole_text(own);
	const int whole = lstrlenW(text ? text : L"");
	const BOOL back = how & FIND_BACK || reach < 0;
	int at = back ? min(own->end, whole) - length : own->start, found = -1;
	/* Without a reach it looks through the rest of the text beyond the range. */
	const int last = back ? (reach ? max(own->end + reach, 0) : 0) : (reach ? min(own->start + reach, whole) : whole) - length;
	for (; text && length && found < 0 && (back ? at >= last : at <= last); at += back ? -1 : 1) {
		if (CompareStringW(LOCALE_USER_DEFAULT, how & FIND_CASE ? 0 : NORM_IGNORECASE, text + at, length, what, length) != CSTR_EQUAL)
			continue;
		if (how & FIND_WORDS && ((at && is_letter(text[at - 1])) || is_letter(text[at + length])))
			continue;
		found = at;
	}
	if (found >= 0) {
		own->start = found;
		own->end = found + length;
	}
	release_memory(text);
	SysFreeString(what);
	return give_flag(out, found >= 0);
}

static HRESULT get_bookmark(object *self, VARIANT *args, int count, VARIANT *out)
{
	WCHAR text[40];
	wsprintfW(text, L"%d,%d", of(self)->start, of(self)->end);
	return give_text(out, text);
}

static HRESULT move_to_bookmark(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR text = count ? text_of(args) : NULL;
	const WCHAR *const comma = text ? StrChrW(text, ',') : NULL;
	if (comma) {
		of(self)->start = StrToIntW(text);
		of(self)->end = StrToIntW(comma + 1);
	}
	SysFreeString(text);
	return give_flag(out, comma != NULL);
}

static HRESULT scroll_to(object *self, VARIANT *args, int count, VARIANT *out)
{
	VARIANT parent;
	get_parent(self, NULL, 0, &parent);
	if (node_of(&parent))
		scroll_into_view(node_of(&parent), is_missing(args, count, 0) || flag_of(args));
	VariantClear(&parent);
	return S_OK;
}

void drop_selection(document *page)
{
	object *const old = page->selection;
	page->selection = NULL;
	object_drop(old);
}

static void select_part(document *page, node *top, int start, int end)
{
	VARIANT made;
	if (is_field(top)) {
		set_focus(page, top);
		if (top->control)
			SendMessageW(top->control, EM_SETSEL, start, end);
		return;
	}
	if (FAILED(give_part(&made, top, start, end)))
		return;
	drop_selection(page);
	page->selection = object_from((IUnknown *)made.pdispVal);
	fire_simple(&page->base.base, L"selectionchange");
}

static HRESULT select_range(object *self, VARIANT *args, int count, VARIANT *out)
{
	select_part(of(self)->top->page, of(self)->top, of(self)->start, of(self)->end);
	return S_OK;
}

static BOOL is_copy(const VARIANT *args, int count)
{
	const BSTR name = count ? text_of(args) : NULL;
	const BOOL same = name && !lstrcmpiW(name, L"Copy");
	SysFreeString(name);
	return same;
}

static void copy_words(document *page, const WCHAR *text)
{
	const SIZE_T size = (lstrlenW(text) + 1) * sizeof(WCHAR);
	const HGLOBAL kept = GlobalAlloc(GMEM_MOVEABLE, size);
	if (!kept)
		return;
	CopyMemory(GlobalLock(kept), text, size);
	GlobalUnlock(kept);
	if (OpenClipboard(page->window)) {
		EmptyClipboard();
		if (SetClipboardData(CF_UNICODETEXT, kept)) {
			CloseClipboard();
			return;
		}
		CloseClipboard();
	}
	GlobalFree(kept);
}

static HRESULT can_command(object *self, VARIANT *args, int count, VARIANT *out) { return give_flag(out, is_copy(args, count)); }
static HRESULT command_state(object *self, VARIANT *args, int count, VARIANT *out) { return give_flag(out, FALSE); }
static HRESULT command_text(object *self, VARIANT *args, int count, VARIANT *out) { return give_text(out, L""); }

static HRESULT do_command(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BOOL copies = is_copy(args, count);
	if (copies) {
		VARIANT text;
		get_text(self, &text);
		copy_words(of(self)->top->page, text.bstrVal);
		VariantClear(&text);
	}
	return give_flag(out, copies);
}

static const member range_members[] = {
	{L"text", get_text, put_text}, {L"htmlText", get_markup}, {L"pasteHTML", .call = paste_markup}, {L"parentElement", .call = get_parent},
	{L"duplicate", .call = copy_range}, {L"inRange", .call = within}, {L"isEqual", .call = equals}, {L"scrollIntoView", .call = scroll_to},
	{L"collapse", .call = collapse}, {L"expand", .call = expand}, {L"move", .call = move_both}, {L"moveStart", .call = move_start},
	{L"moveEnd", .call = move_end}, {L"select", .call = select_range}, {L"moveToElementText", .call = move_to_element},
	{L"setEndPoint", .call = set_end_point}, {L"compareEndPoints", .call = compare_end_points}, {L"findText", .call = find_text},
	{L"moveToPoint", .call = move_to_point}, {L"getBookmark", .call = get_bookmark}, {L"moveToBookmark", .call = move_to_bookmark},
	{L"queryCommandSupported", .call = can_command}, {L"queryCommandEnabled", .call = can_command}, {L"queryCommandState", .call = command_state},
	{L"queryCommandIndeterm", .call = command_state}, {L"queryCommandText", .call = command_text}, {L"queryCommandValue", .call = command_state},
	{L"execCommand", .call = do_command}, {0}};
static const face *const range_faces[] = {&face_IHTMLTxtRange, NULL};
static const member *const range_tables[] = {range_members, NULL};
static class_info range_class = {range_faces, range_tables, destroy_range};

static const range *range_of(const VARIANT *args, int count, int index)
{
	object *const found = index < count ? object_from((IUnknown *)dispatch_of(args + index)) : NULL;
	return found && found->kind == &range_class ? (range *)found : NULL;
}

static HRESULT give_part(VARIANT *out, node *top, int start, int end)
{
	range *const made = object_create(&range_class, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->top = top;
	made->start = start;
	made->end = end;
	object_add(&top->base);
	return give_object(out, &made->base);
}

HRESULT give_range(VARIANT *out, node *top)
{
	const range whole = {{0}, top};
	return give_part(out, top, 0, whole_length(&whole));
}

/* ---- the selection ---- */

typedef struct {
	object base;
	document *page;
} selection;

static document *page_of(object *self) { return ((selection *)self)->page; }

static void destroy_selection(object *self) { object_drop(&page_of(self)->base.base); }

/* What is selected now: within the field that is typed into, or on the page. */
static BOOL selected(document *page, node **top, int *start, int *end)
{
	const range *const kept = (range *)page->selection;
	*start = *end = 0;
	if (page->active && page->active->control && is_field(page->active)) {
		DWORD from = 0, to = 0;
		SendMessageW(page->active->control, EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
		*top = page->active;
		*start = from;
		*end = to;
		return from != to;
	}
	*top = kept ? kept->top : &page->base;
	if (kept) {
		*start = kept->start;
		*end = kept->end;
	}
	return *end > *start;
}

static HRESULT get_type(object *self, VARIANT *out)
{
	node *top;
	int start, end;
	return give_text(out, selected(page_of(self), &top, &start, &end) ? L"Text" : L"None");
}

static HRESULT get_detail(object *self, VARIANT *out) { return give_text(out, L"undefined"); }

static HRESULT make_range(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *top;
	int start, end;
	selected(page_of(self), &top, &start, &end);
	return give_part(out, top, start, end);
}

static HRESULT empty(object *self, VARIANT *args, int count, VARIANT *out)
{
	drop_selection(page_of(self));
	return S_OK;
}

static HRESULT clear(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *top;
	int start, end;
	if (selected(page_of(self), &top, &start, &end)) {
		range gone = {{0}, top, start, end};
		if (is_field(top))
			SendMessageW(top->control, WM_CLEAR, 0, 0);
		else
			cut(&gone);
	}
	drop_selection(page_of(self));
	return S_OK;
}

static HRESULT word(object *self, VARIANT *args, int count, VARIANT *out)
{
	VARIANT made;
	HRESULT status = make_range(self, NULL, 0, &made);
	if (SUCCEEDED(status)) {
		status = get_text(object_from((IUnknown *)made.pdispVal), out);
		VariantClear(&made);
	}
	return status;
}

static const member selection_members[] = {{L"type", get_type}, {L"typeDetail", get_detail}, {L"createRange", .call = make_range},
	{L"empty", .call = empty}, {L"removeAllRanges", .call = empty}, {L"clear", .call = clear}, {L"toString", .call = word}, {0}};
static const face *const selection_faces[] = {&face_IHTMLSelectionObject, &face_IHTMLSelectionObject2, NULL};
static const member *const selection_tables[] = {selection_members, NULL};
static class_info selection_class = {selection_faces, selection_tables, destroy_selection};

HRESULT give_selection(VARIANT *out, document *page)
{
	selection *const made = object_create(&selection_class, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->page = page;
	object_add(&page->base.base);
	return give_object(out, &made->base);
}

void copy_selection(document *page)
{
	VARIANT made, text;
	if (FAILED(give_selection(&made, page)))
		return;
	if (SUCCEEDED(word(object_from((IUnknown *)made.pdispVal), NULL, 0, &text))) {
		if (*text.bstrVal)
			copy_words(page, text.bstrVal);
		VariantClear(&text);
	}
	VariantClear(&made);
}

void select_page(document *page)
{
	const range whole = {{0}, &page->base};
	select_part(page, &page->base, 0, whole_length(&whole));
}
