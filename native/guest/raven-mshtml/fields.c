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

void set_field_value(node *field, const WCHAR *value)
{
	if (is_tag(field, L"select")) {
		const int length = select_length(field);
		int index;
		for (index = 0; index < length; ++index) {
			WCHAR *const own = option_value(select_option(field, index));
			const BOOL same = own && !lstrcmpW(own, value);
			release_memory(own);
			if (same)
				break;
		}
		set_select_index(field, index < length ? index : -1);
		return;
	}
	if (is_check(field) || is_push(field) || has_type(field, L"hidden") || is_tag(field, L"button") || is_tag(field, L"option")) {
		set_attribute(field, L"value", value);
		return;
	}
	release_memory(field->value);
	field->value = copy_text(value);
	field->changed = TRUE;
	if (field->control && !field->page->finding)
		SetWindowTextW(field->control, value);
	refresh_view(field->page);
}

BOOL field_checked(node *field) { return is_check(field) && (field->checked_set ? field->checked : attribute_of(field, L"checked") != NULL); }

node *form_of(node *field)
{
	while (field && !is_tag(field, L"form"))
		field = field->parent;
	return field;
}

static node *top_of(node *one)
{
	while (one->parent)
		one = one->parent;
	return one;
}

void set_field_checked(node *field, BOOL checked)
{
	/* One radio button of a name is on within a form. */
	if (checked && has_type(field, L"radio") && attribute_of(field, L"name")) {
		node *const form = form_of(field), *const top = form ? form : top_of(field);
		node *one;
		for (one = top; one; one = node_after(one, top))
			if (one != field && has_type(one, L"radio") && form_of(one) == form && attribute_of(one, L"name") &&
				!lstrcmpiW(attribute_of(one, L"name"), attribute_of(field, L"name"))) {
				one->checked = FALSE;
				one->checked_set = TRUE;
			}
	}
	field->checked = checked;
	field->checked_set = TRUE;
	refresh_view(field->page);
}

/* ---- lists ---- */

node *select_option(const node *list, int index)
{
	node *one;
	for (one = list->first; one && index >= 0; one = node_after(one, list))
		if (is_tag(one, L"option") && !index--)
			return one;
	return NULL;
}

int select_length(const node *list)
{
	node *one;
	int count = 0;
	for (one = list->first; one; one = node_after(one, list))
		count += is_tag(one, L"option");
	return count;
}

static node *list_of(node *option)
{
	while (option && !is_tag(option, L"select"))
		option = option->parent;
	return option;
}

static int list_rows(const node *list)
{
	const WCHAR *const size = attribute_of(list, L"size");
	return size && StrToIntW(size) > 0 ? StrToIntW(size) : attribute_of(list, L"multiple") ? 4 : 1;
}

int select_index(node *list)
{
	node *one;
	int index = 0, found = -1;
	if (list->changed && !attribute_of(list, L"multiple"))
		return list->chosen < select_length(list) ? list->chosen : -1;
	for (one = list->first; one; one = node_after(one, list))
		if (is_tag(one, L"option")) {
			if (one->checked_set ? one->checked : attribute_of(one, L"selected") != NULL) {
				found = index;
				if (attribute_of(list, L"multiple"))
					break;
			}
			++index;
		}
	return found < 0 && index && list_rows(list) == 1 ? 0 : found;
}

void set_select_index(node *list, int index)
{
	node *one;
	int at = 0;
	for (one = list->first; one; one = node_after(one, list))
		if (is_tag(one, L"option")) {
			one->checked = at++ == index;
			one->checked_set = TRUE;
		}
	list->chosen = index;
	list->changed = TRUE;
	if (list->control && !list->page->finding)
		SendMessageW(list->control, list_rows(list) > 1 ? LB_SETCURSEL : CB_SETCURSEL, index, 0);
	refresh_view(list->page);
}

BOOL option_chosen(node *option)
{
	node *const list = list_of(option);
	if (!list)
		return option->checked_set ? option->checked : attribute_of(option, L"selected") != NULL;
	if (attribute_of(list, L"multiple"))
		return option->checked_set ? option->checked : attribute_of(option, L"selected") != NULL;
	return select_option(list, select_index(list)) == option;
}

static int option_index(const node *option)
{
	node *const list = list_of((node *)option);
	node *one;
	int index = 0;
	for (one = list ? list->first : NULL; one; one = node_after(one, list))
		if (one == option)
			return index;
		else
			index += is_tag(one, L"option");
	return 0;
}

void choose_option(node *option, BOOL chosen)
{
	node *const list = list_of(option);
	if (list && !attribute_of(list, L"multiple")) {
		if (chosen)
			set_select_index(list, option_index(option));
		else if (option_chosen(option))
			set_select_index(list, list_rows(list) == 1 ? 0 : -1);
		return;
	}
	option->checked = chosen;
	option->checked_set = TRUE;
	refresh_view(option->page);
}

/* ---- forms ---- */

void reset_form(node *form)
{
	node *one;
	if (!fire_simple(&form->base, L"reset"))
		return;
	for (one = form; one; one = node_after(one, form)) {
		one->changed = one->checked_set = FALSE;
		release_memory(one->value);
		one->value = NULL;
		if (one->control && one->type == NODE_ELEMENT && is_typed(one)) {
			WCHAR *const text = field_value(one);
			SetWindowTextW(one->control, text);
			release_memory(text);
		}
	}
	refresh_view(form->page);
}

static void add_encoded(builder *into, const WCHAR *text)
{
	char *const bytes = narrow(text, -1);
	const unsigned char *at;
	for (at = (const unsigned char *)bytes; at && *at; ++at) {
		WCHAR code[4];
		if (IsCharAlphaNumericA((char)*at) && *at < 0x80) {
			add_char(into, *at);
		} else if (StrChrW(L"-_.*", *at)) {
			add_char(into, *at);
		} else if (*at == ' ') {
			add_char(into, '+');
		} else {
			wsprintfW(code, L"%%%02X", *at);
			add_text(into, code);
		}
	}
	release_memory(bytes);
}

static void add_pair(builder *into, const WCHAR *name, const WCHAR *value)
{
	if (into->length)
		add_char(into, '&');
	add_encoded(into, name);
	add_char(into, '=');
	add_encoded(into, value ? value : L"");
}

static void add_field(builder *into, node *field, const node *by)
{
	const WCHAR *const name = attribute_of(field, L"name");
	WCHAR *value;
	if (!name || !*name || is_disabled(field) || (is_check(field) && !field_checked(field)) ||
		((is_push(field) || has_type(field, L"image") || is_tag(field, L"button")) && field != by))
		return;
	if (is_tag(field, L"select")) {
		const int length = select_length(field);
		int index;
		for (index = 0; index < length; ++index) {
			node *const option = select_option(field, index);
			if (option_chosen(option)) {
				value = option_value(option);
				add_pair(into, name, value);
				release_memory(value);
			}
		}
		return;
	}
	value = field_value(field);
	add_pair(into, name, value);
	release_memory(value);
}

void submit_form(node *form, node *by)
{
	const WCHAR *const action = attribute_of(form, L"action"), *const method = attribute_of(form, L"method"), *const target = attribute_of(form, L"target");
	const WCHAR *const where = action && *action ? action : form->page->address ? form->page->address : L"";
	builder text = {0}, whole = {0};
	node *one;
	for (one = form->first; one; one = node_after(one, form))
		if (one->type == NODE_ELEMENT && one->tag->flags & TAG_FIELD)
			add_field(&text, one, by);
	if (method && !lstrcmpiW(method, L"post") && StrCmpNIW(where, L"javascript:", 11)) {
		char *const body = narrow(text.text ? text.text : L"", -1);
		if (body)
			post(form->page, where, target, body);
		release_memory(body);
	} else {
		const int length = StrCSpnW(where, L"?#");
		if (!StrCmpNIW(where, L"javascript:", 11) || !StrCmpNIW(where, L"mailto:", 7)) {
			add_text(&whole, where);
		} else {
			add_part(&whole, where, length);
			add_char(&whole, '?');
			add_text(&whole, text.text);
		}
		navigate(form->page, whole.text, target);
	}
	release_memory(whole.text);
	release_memory(text.text);
}

static void ask_to_submit(node *form, node *by)
{
	if (fire_simple(&form->base, L"submit"))
		submit_form(form, by);
}

void click_field(node *field)
{
	node *const form = form_of(field);
	const WCHAR *const type = input_type(field);
	if (is_disabled(field))
		return;
	if (is_check(field)) {
		const BOOL before = field_checked(field);
		if (before && has_type(field, L"radio"))
			return;
		set_field_checked(field, !before);
		fire_simple(&field->base, L"change");
	} else if (has_type(field, L"file")) {
		WCHAR *const chosen = ask_file(field->page);
		if (chosen) {
			set_field_value(field, chosen);
			fire_simple(&field->base, L"change");
		}
		release_memory(chosen);
	} else if (is_tag(field, L"button") || is_tag(field, L"input")) {
		if (form && (!lstrcmpW(type, L"submit") || !lstrcmpW(type, L"image")))
			ask_to_submit(form, field);
		else if (form && !lstrcmpW(type, L"reset"))
			reset_form(form);
	}
}

/* ---- windows over fields ---- */

static HFONT font_of(node *field, COLORREF *color)
{
	COLORREF ink = GetSysColor(COLOR_WINDOWTEXT);
	HFONT font = field->page->layout && field->number >= 0 ? html_font(field->page->layout, field->number, &ink) : NULL;
	if (color)
		*color = ink;
	return font ? font : GetStockObject(DEFAULT_GUI_FONT);
}

/* A field without a border of its styles has the sunken one of the system. */
static BOOL has_own_border(node *field)
{
	char text[32];
	return html_computed(field->page->layout, field->number, "border-top-style", text, sizeof text) && lstrcmpA(text, "none");
}

static void field_inside(node *field, RECT *box)
{
	if (!has_own_border(field))
		InflateRect(box, -2, -2);
}

/* Keeps what was typed, and lets the keys the page uses through to it. */
static LRESULT CALLBACK typed_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	const WNDPROC own = (WNDPROC)GetPropW(handle, L"raven.mshtml.proc");
	node *const field = (node *)GetPropW(handle, L"raven.mshtml.field");
	if (field && (message == WM_KEYDOWN || message == WM_CHAR)) {
		MSG key = {handle, message, word, value};
		if (translate_key(field->page, &key))
			return 0;
		word = key.wParam;
	}
	if (field && message >= WM_MOUSEFIRST && message <= WM_MBUTTONDBLCLK) {
		POINT place = {(short)LOWORD(value), (short)HIWORD(value)};
		MapWindowPoints(handle, field->page->window, &place, 1);
		if (hear_pointer(field->page, message, place.x, place.y, word))
			return 0;
	}
	if (field && message == WM_KILLFOCUS && (HWND)word != field->page->window && !IsChild(handle, (HWND)word))
		set_focus(field->page, NULL);
	if (message == WM_NCDESTROY) {
		RemovePropW(handle, L"raven.mshtml.field");
		RemovePropW(handle, L"raven.mshtml.proc");
	}
	return own ? CallWindowProcW(own, handle, message, word, value) : DefWindowProcW(handle, message, word, value);
}

static void fill_list(node *list, HWND control, BOOL box)
{
	const int length = select_length(list);
	int index;
	for (index = 0; index < length; ++index) {
		node *const option = select_option(list, index);
		builder text = {0};
		option_text(option, &text);
		SendMessageW(control, box ? LB_ADDSTRING : CB_ADDSTRING, 0, (LPARAM)(text.text ? text.text : L""));
		release_memory(text.text);
		if (box && attribute_of(list, L"multiple") && option_chosen(option))
			SendMessageW(control, LB_SETSEL, TRUE, index);
	}
	if (!attribute_of(list, L"multiple"))
		SendMessageW(control, box ? LB_SETCURSEL : CB_SETCURSEL, select_index(list), 0);
}

void open_field(node *field)
{
	document *const page = field->page;
	const BOOL list = is_tag(field, L"select"), rows = list && list_rows(field) > 1;
	const WCHAR *const most = attribute_of(field, L"maxlength");
	DWORD style = WS_CHILD | WS_VISIBLE;
	RECT box;
	if (field->control || !page->window || is_disabled(field) || (!list && !is_typed(field)) || !element_box(field, TRUE, &box))
		return;
	field_inside(field, &box);
	OffsetRect(&box, -page->scroll_x, -page->scroll_y);
	if (rows)
		style |= WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | (attribute_of(field, L"multiple") ? LBS_EXTENDEDSEL : 0);
	else if (list)
		style |= CBS_DROPDOWNLIST | WS_VSCROLL;
	else if (is_tag(field, L"textarea"))
		style |= ES_MULTILINE | ES_WANTRETURN | WS_VSCROLL | ES_AUTOVSCROLL;
	else
		style |= ES_AUTOHSCROLL | (has_type(field, L"password") ? ES_PASSWORD : 0);
	if (attribute_of(field, L"readonly"))
		style |= ES_READONLY;
	field->control = CreateWindowExW(0, rows ? L"LISTBOX" : list ? L"COMBOBOX" : L"EDIT", NULL, style, box.left, box.top, box.right - box.left,
		list && !rows ? 200 : box.bottom - box.top, page->window, NULL, module, NULL);
	if (!field->control)
		return;
	SetPropW(field->control, L"raven.mshtml.field", field);
	SetPropW(field->control, L"raven.mshtml.proc", (HANDLE)GetWindowLongPtrW(field->control, GWLP_WNDPROC));
	SetWindowLongPtrW(field->control, GWLP_WNDPROC, (LONG_PTR)typed_proc);
	SendMessageW(field->control, WM_SETFONT, (WPARAM)font_of(field, NULL), FALSE);
	if (list) {
		fill_list(field, field->control, rows);
	} else {
		WCHAR *const text = field_value(field);
		SendMessageW(field->control, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(1, 1));
		if (most && StrToIntW(most) > 0)
			SendMessageW(field->control, EM_LIMITTEXT, StrToIntW(most), 0);
		page->finding = TRUE;
		SetWindowTextW(field->control, text);
		page->finding = FALSE;
		release_memory(text);
	}
	SetFocus(field->control);
}

void close_field(node *field)
{
	const HWND control = field->control;
	if (!control)
		return;
	field->control = NULL;
	RemovePropW(control, L"raven.mshtml.field");
	DestroyWindow(control);
}

void close_fields(document *page)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base)) {
		if (one->type == NODE_ELEMENT)
			close_field(one);
		if (one->content)
			hide_view(one->content);
	}
}

/* What the user did in a window over a field. */
void field_command(document *page, HWND control, UINT code)
{
	node *const field = (node *)GetPropW(control, L"raven.mshtml.field");
	if (!field || field->page != page || page->finding)
		return;
	object_add(&field->base);
	/* What is written back below comes from the window and does not go there again. */
	page->finding = TRUE;
	if (is_tag(field, L"select")) {
		const BOOL rows = list_rows(field) > 1;
		if (code == (rows ? LBN_SELCHANGE : CBN_SELCHANGE)) {
			if (rows && attribute_of(field, L"multiple")) {
				const int length = select_length(field);
				int index;
				for (index = 0; index < length; ++index) {
					node *const option = select_option(field, index);
					option->checked = SendMessageW(control, LB_GETSEL, index, 0) > 0;
					option->checked_set = TRUE;
				}
			} else {
				set_select_index(field, (int)SendMessageW(control, rows ? LB_GETCURSEL : CB_GETCURSEL, 0, 0));
			}
			page->finding = FALSE;
			fire_simple(&field->base, L"change");
		}
	} else if (code == EN_CHANGE) {
		const int length = GetWindowTextLengthW(control);
		WCHAR *const text = allocate((length + 1) * sizeof *text);
		if (text) {
			GetWindowTextW(control, text, length + 1);
			release_memory(field->value);
			field->value = text;
			field->changed = TRUE;
		}
		page->finding = FALSE;
		fire_simple(&field->base, L"propertychange");
		fire_simple(&field->base, L"input");
	}
	page->finding = FALSE;
	object_drop(&field->base);
}

/* ---- frames ---- */

/* Shares a length out among "20%,*,100" of a set of frames. */
static int share(const WCHAR *list, int whole, int *out, int most)
{
	int count = 0, taken = 0, stars = 0, index;
	int kinds[32];
	if (!list || !*list) {
		out[0] = whole;
		return 1;
	}
	while (*list && count < most) {
		const int value = StrToIntW(list + StrSpnW(list, L" ")), length = StrCSpnW(list, L",");
		const WCHAR *const mark = StrPBrkW(list, L"*%,");
		kinds[count] = mark && *mark == '*' ? 1 : 0;
		out[count] = kinds[count] ? (value ? value : 1) : mark && *mark == '%' ? whole * value / 100 : value;
		if (kinds[count])
			stars += out[count];
		else
			taken += out[count];
		++count;
		list += length + (list[length] == ',');
	}
	if (stars) {
		const int left = whole > taken ? whole - taken : 0;
		for (index = 0; index < count; ++index)
			if (kinds[index])
				out[index] = left * out[index] / stars;
	} else if (taken) {
		for (index = 0; index < count; ++index)
			out[index] = out[index] * whole / taken;
	}
	/* What rounding left goes to the last. */
	for (index = taken = 0; index < count - 1; ++index)
		taken += out[index];
	if (count)
		out[count - 1] = whole - taken;
	return count;
}

static void place_frames(node *set, const RECT *box)
{
	int rows[32], columns[32];
	const int row_count = share(attribute_of(set, L"rows"), box->bottom - box->top, rows, 32);
	const int column_count = share(attribute_of(set, L"cols"), box->right - box->left, columns, 32);
	int row, column, top = box->top;
	node *child = set->first;
	for (row = 0; row < row_count; top += rows[row++]) {
		int left = box->left;
		for (column = 0; column < column_count; left += columns[column++]) {
			RECT cell;
			while (child && !is_tag(child, L"frame") && !is_tag(child, L"frameset"))
				child = child->next;
			if (!child)
				return;
			SetRect(&cell, left, top, left + columns[column], top + rows[row]);
			if (is_tag(child, L"frameset"))
				place_frames(child, &cell);
			else if (child->content)
				show_view(child->content, set->page->window, &cell);
			child = child->next;
		}
	}
}

void place_fields(document *page)
{
	node *one;
	RECT box;
	if (!page->window)
		return;
	for (one = &page->base; one; one = node_after(one, &page->base)) {
		if (one->type != NODE_ELEMENT)
			continue;
		if (is_tag(one, L"frameset")) {
			GetClientRect(page->window, &box);
			place_frames(one, &box);
			return;
		}
		if (one->held)
			move_object(one);
		if (!one->control && !(one->content && is_tag(one, L"iframe")))
			continue;
		if (!element_box(one, TRUE, &box)) {
			if (one->content)
				hide_view(one->content);
			continue;
		}
		OffsetRect(&box, -page->scroll_x, -page->scroll_y);
		if (one->content) {
			show_view(one->content, page->window, &box);
		} else {
			field_inside(one, &box);
			SetWindowPos(one->control, NULL, box.left, box.top, box.right - box.left,
				is_tag(one, L"select") && list_rows(one) == 1 ? 200 : box.bottom - box.top, SWP_NOZORDER | SWP_NOACTIVATE);
		}
	}
}

/* ---- sizes and drawing ---- */

static const WCHAR *push_label(const node *field)
{
	const WCHAR *const value = attribute_of(field, L"value");
	return value ? value : has_type(field, L"submit") ? L"Submit" : has_type(field, L"reset") ? L"Reset" : L"";
}

void field_size(node *field, SIZE *size)
{
	const HDC dc = CreateCompatibleDC(NULL);
	const HGDIOBJ old = SelectObject(dc, font_of(field, NULL));
	const WCHAR *const width = attribute_of(field, L"size"), *const rows = attribute_of(field, L"rows"), *const columns = attribute_of(field, L"cols");
	TEXTMETRICW metrics;
	GetTextMetricsW(dc, &metrics);
	size->cx = 150;
	size->cy = metrics.tmHeight + 6;
	if (is_tag(field, L"iframe") || is_tag(field, L"object") || is_tag(field, L"embed") || is_tag(field, L"applet")) {
		size->cx = is_tag(field, L"iframe") ? 300 : 0;
		size->cy = is_tag(field, L"iframe") ? 150 : 0;
		if (field->held) {
			IOleObject *shown;
			SIZEL extent;
			if (SUCCEEDED(IUnknown_QueryInterface(field->held, &IID_IOleObject, (void **)&shown))) {
				if (SUCCEEDED(IOleObject_GetExtent(shown, DVASPECT_CONTENT, &extent))) {
					size->cx = MulDiv(extent.cx, GetDeviceCaps(dc, LOGPIXELSX), 2540);
					size->cy = MulDiv(extent.cy, GetDeviceCaps(dc, LOGPIXELSY), 2540);
				}
				IOleObject_Release(shown);
			}
		}
	} else if (is_tag(field, L"textarea")) {
		size->cx = metrics.tmAveCharWidth * (columns && StrToIntW(columns) > 0 ? StrToIntW(columns) : 20) + GetSystemMetrics(SM_CXVSCROLL) + 6;
		size->cy = metrics.tmHeight * (rows && StrToIntW(rows) > 0 ? StrToIntW(rows) : 2) + 6;
	} else if (is_tag(field, L"select")) {
		const int length = select_length(field), shown = list_rows(field);
		int index;
		size->cx = 0;
		for (index = 0; index < length; ++index) {
			builder text = {0};
			SIZE own = {0};
			option_text(select_option(field, index), &text);
			if (text.text)
				GetTextExtentPoint32W(dc, text.text, text.length, &own);
			release_memory(text.text);
			if (own.cx > size->cx)
				size->cx = own.cx;
		}
		size->cx += GetSystemMetrics(SM_CXVSCROLL) + 10;
		size->cy = metrics.tmHeight * shown + 6;
	} else if (is_check(field)) {
		size->cx = size->cy = 13;
	} else if (is_push(field)) {
		SIZE own = {0};
		const WCHAR *const label = push_label(field);
		GetTextExtentPoint32W(dc, label, lstrlenW(label), &own);
		size->cx = own.cx + 16;
		size->cy = metrics.tmHeight + 8;
	} else if (has_type(field, L"image")) {
		WCHAR *const address = attribute_of(field, L"src") ? join_address(field->page, attribute_of(field, L"src")) : NULL;
		const picture *const drawn = address ? find_picture(field->page, address) : NULL;
		size->cx = drawn ? drawn->size.cx : 0;
		size->cy = drawn ? drawn->size.cy : 0;
		release_memory(address);
	} else {
		size->cx = metrics.tmAveCharWidth * (width && StrToIntW(width) > 0 ? StrToIntW(width) : 20) + 6 + (has_type(field, L"file") ? 80 : 0);
	}
	SelectObject(dc, old);
	DeleteDC(dc);
}

static void draw_words(HDC dc, const WCHAR *text, RECT box, UINT how, BOOL faded)
{
	if (faded)
		SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
	DrawTextW(dc, text, -1, &box, how | DT_NOPREFIX);
}

static BOOL has_background(node *field)
{
	char text[32];
	return html_computed(field->page->layout, field->number, "background-color", text, sizeof text) && lstrcmpA(text, "transparent");
}

static void draw_list(node *list, HDC dc, RECT box, BOOL faded)
{
	const int rows = list_rows(list);
	TEXTMETRICW metrics;
	int index;
	GetTextMetricsW(dc, &metrics);
	if (rows == 1) {
		node *const option = select_option(list, select_index(list));
		RECT arrow = box;
		builder text = {0};
		arrow.left = arrow.right - GetSystemMetrics(SM_CXVSCROLL);
		DrawFrameControl(dc, &arrow, DFC_SCROLL, DFCS_SCROLLCOMBOBOX | (faded ? DFCS_INACTIVE : 0));
		box.right = arrow.left;
		box.left += 3;
		if (option)
			option_text(option, &text);
		draw_words(dc, text.text ? text.text : L"", box, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, faded);
		release_memory(text.text);
		return;
	}
	for (index = 0; box.top < box.bottom; ++index, box.top += metrics.tmHeight) {
		node *const option = select_option(list, index);
		RECT line = box;
		builder text = {0};
		COLORREF before = GetTextColor(dc);
		if (!option)
			return;
		line.bottom = line.top + metrics.tmHeight;
		option_text(option, &text);
		if (option_chosen(option)) {
			FillRect(dc, &line, GetSysColorBrush(COLOR_HIGHLIGHT));
			SetTextColor(dc, GetSysColor(COLOR_HIGHLIGHTTEXT));
		}
		line.left += 2;
		draw_words(dc, text.text ? text.text : L"", line, DT_SINGLELINE | DT_END_ELLIPSIS, faded);
		SetTextColor(dc, before);
		release_memory(text.text);
	}
}

void draw_field(node *field, HDC dc, const RECT *place)
{
	const int saved = SaveDC(dc);
	const BOOL faded = is_disabled(field);
	RECT box = *place;
	COLORREF color;
	IntersectClipRect(dc, box.left, box.top, box.right, box.bottom);
	SelectObject(dc, font_of(field, &color));
	SetTextColor(dc, color);
	SetBkMode(dc, TRANSPARENT);
	if (is_tag(field, L"iframe")) {
		if (field->content && !field->content->window)
			draw_page(field->content, dc, &box, &box);
	} else if (is_tag(field, L"object") || is_tag(field, L"embed") || is_tag(field, L"applet")) {
		if (field->held)
			OleDraw(field->held, DVASPECT_CONTENT, dc, &box);
	} else if (is_check(field)) {
		const int side = 13;
		box.left += (box.right - box.left - side) / 2;
		box.top += (box.bottom - box.top - side) / 2;
		box.right = box.left + side;
		box.bottom = box.top + side;
		DrawFrameControl(dc, &box, DFC_BUTTON, (has_type(field, L"radio") ? DFCS_BUTTONRADIO : DFCS_BUTTONCHECK) | (field_checked(field) ? DFCS_CHECKED : 0) |
			(faded ? DFCS_INACTIVE : 0));
	} else if (has_type(field, L"image")) {
		WCHAR *const address = attribute_of(field, L"src") ? join_address(field->page, attribute_of(field, L"src")) : NULL;
		const picture *const drawn = address ? find_picture(field->page, address) : NULL;
		if (drawn)
			draw_picture(drawn, dc, &box);
		release_memory(address);
	} else if (is_push(field)) {
		const BOOL down = field->page->pressed == field && field->page->hovered == field;
		if (!has_own_border(field))
			DrawFrameControl(dc, &box, DFC_BUTTON, DFCS_BUTTONPUSH | (down ? DFCS_PUSHED : 0));
		if (down)
			OffsetRect(&box, 1, 1);
		draw_words(dc, push_label(field), box, DT_SINGLELINE | DT_CENTER | DT_VCENTER, faded);
		if (field->page->active == field && GetFocus() == field->page->window) {
			InflateRect(&box, -3, -3);
			DrawFocusRect(dc, &box);
		}
	} else {
		WCHAR *text;
		if (!has_own_border(field)) {
			DrawEdge(dc, &box, EDGE_SUNKEN, BF_RECT | BF_ADJUST);
		}
		if (!has_background(field))
			FillRect(dc, &box, GetSysColorBrush(faded ? COLOR_BTNFACE : COLOR_WINDOW));
		if (is_tag(field, L"select")) {
			draw_list(field, dc, box, faded);
		} else if ((text = field_value(field))) {
			if (has_type(field, L"password")) {
				WCHAR *at;
				for (at = text; *at; ++at)
					*at = 0x25cf;
			}
			box.left += 1;
			if (has_type(field, L"file")) {
				RECT button = box;
				button.left = button.right - 76;
				box.right = button.left - 2;
				DrawFrameControl(dc, &button, DFC_BUTTON, DFCS_BUTTONPUSH);
				draw_words(dc, L"Browse...", button, DT_SINGLELINE | DT_CENTER | DT_VCENTER, faded);
			}
			draw_words(dc, text, box, is_tag(field, L"textarea") ? DT_WORDBREAK | DT_EDITCONTROL : DT_SINGLELINE | DT_VCENTER, faded);
			release_memory(text);
		}
	}
	RestoreDC(dc, saved);
}

/* ---- members ---- */

static HRESULT get_value(object *self, VARIANT *out)
{
	WCHAR *const value = field_value(of(self));
	const HRESULT status = give_text(out, value ? value : L"");
	release_memory(value);
	return status;
}

static HRESULT put_value(object *self, VARIANT *value)
{
	const BSTR text = value->vt == VT_NULL ? SysAllocString(L"") : text_of(value);
	set_field_value(of(self), text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_default_value(object *self, VARIANT *out)
{
	WCHAR *const value = markup_value(of(self));
	const HRESULT status = give_text(out, value ? value : L"");
	release_memory(value);
	return status;
}

static HRESULT put_default_value(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	if (is_tag(of(self), L"textarea"))
		object_write_name(self, L"textContent", value);
	else
		set_attribute(of(self), L"value", text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_type(object *self, VARIANT *out)
{
	if (is_tag(of(self), L"select"))
		return give_text(out, attribute_of(of(self), L"multiple") ? L"select-multiple" : L"select-one");
	return give_text(out, is_tag(of(self), L"textarea") ? L"textarea" : input_type(of(self)));
}

static HRESULT put_type(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	set_attribute(of(self), L"type", text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_checked(object *self, VARIANT *out) { return give_flag(out, field_checked(of(self))); }

static HRESULT put_checked(object *self, VARIANT *value)
{
	set_field_checked(of(self), flag_of(value));
	return S_OK;
}

static HRESULT get_form(object *self, VARIANT *out) { return give_node(out, form_of(of(self))); }

static HRESULT select_text(object *self, VARIANT *args, int count, VARIANT *out)
{
	set_focus(of(self)->page, of(self));
	if (of(self)->control)
		SendMessageW(of(self)->control, EM_SETSEL, 0, -1);
	return S_OK;
}

static HRESULT selection_edge(object *self, VARIANT *out, BOOL end)
{
	DWORD from = 0, to = 0;
	if (of(self)->control)
		SendMessageW(of(self)->control, EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
	return give_number(out, end ? to : from);
}

static HRESULT get_selection_start(object *self, VARIANT *out) { return selection_edge(self, out, FALSE); }
static HRESULT get_selection_end(object *self, VARIANT *out) { return selection_edge(self, out, TRUE); }

static HRESULT set_selection(object *self, VARIANT *args, int count, VARIANT *out)
{
	set_focus(of(self)->page, of(self));
	if (of(self)->control && count > 1)
		SendMessageW(of(self)->control, EM_SETSEL, number_of(args, 0), number_of(args + 1, -1));
	return S_OK;
}

static HRESULT field_range(object *self, VARIANT *args, int count, VARIANT *out) { return give_range(out, of(self)); }

const member input_members[] = {
	{L"type", get_type, put_type},
	{L"value", get_value, put_value},
	{L"defaultValue", get_default_value, put_default_value},
	{L"checked", get_checked, put_checked},
	{L"status", get_checked, put_checked},
	{L"defaultChecked", .attribute = L"checked", .kind = AS_FLAG},
	{L"indeterminate", .attribute = L"indeterminate", .kind = AS_FLAG},
	{L"form", get_form},
	{L"name", .attribute = L"name", .kind = AS_TEXT},
	{L"size", .attribute = L"size", .kind = AS_NUMBER, .otherwise = 20},
	{L"maxLength", .attribute = L"maxlength", .kind = AS_NUMBER, .otherwise = 0x7fffffff},
	{L"readOnly", .attribute = L"readonly", .kind = AS_FLAG},
	{L"src", .attribute = L"src", .kind = AS_ADDRESS},
	{L"alt", .attribute = L"alt", .kind = AS_TEXT},
	{L"align", .attribute = L"align", .kind = AS_TEXT},
	{L"border", .attribute = L"border", .kind = AS_VALUE},
	{L"width", .attribute = L"width", .kind = AS_NUMBER},
	{L"height", .attribute = L"height", .kind = AS_NUMBER},
	{L"accept", .attribute = L"accept", .kind = AS_TEXT},
	{L"useMap", .attribute = L"usemap", .kind = AS_TEXT},
	{L"select", .call = select_text},
	{L"selectionStart", get_selection_start},
	{L"selectionEnd", get_selection_end},
	{L"setSelectionRange", .call = set_selection},
	{L"createTextRange", .call = field_range},
	{0}};

const member textarea_members[] = {
	{L"type", get_type},
	{L"value", get_value, put_value},
	{L"defaultValue", get_default_value, put_default_value},
	{L"form", get_form},
	{L"name", .attribute = L"name", .kind = AS_TEXT},
	{L"rows", .attribute = L"rows", .kind = AS_NUMBER, .otherwise = 2},
	{L"cols", .attribute = L"cols", .kind = AS_NUMBER, .otherwise = 20},
	{L"wrap", .attribute = L"wrap", .kind = AS_TEXT},
	{L"readOnly", .attribute = L"readonly", .kind = AS_FLAG},
	{L"select", .call = select_text},
	{L"selectionStart", get_selection_start},
	{L"selectionEnd", get_selection_end},
	{L"setSelectionRange", .call = set_selection},
	{L"createTextRange", .call = field_range},
	{0}};

const member button_members[] = {
	{L"type", get_type, put_type},
	{L"value", .attribute = L"value", .kind = AS_TEXT},
	{L"name", .attribute = L"name", .kind = AS_TEXT},
	{L"form", get_form},
	{L"createTextRange", .call = field_range},
	{0}};

static HRESULT label_form(object *self, VARIANT *out)
{
	node *const field = find_by_id(of(self)->page, attribute_of(of(self), L"for"), FALSE);
	return give_node(out, field ? form_of(field) : NULL);
}

const member label_members[] = {{L"htmlFor", .attribute = L"for", .kind = AS_TEXT}, {L"form", label_form}, {0}};

/* ---- lists as objects ---- */

static HRESULT get_options(object *self, VARIANT *out) { return give_shared(out, self); }
static HRESULT get_index(object *self, VARIANT *out) { return give_number(out, select_index(of(self))); }

static HRESULT put_index(object *self, VARIANT *value)
{
	set_select_index(of(self), number_of(value, -1));
	return S_OK;
}

static HRESULT get_select_length(object *self, VARIANT *out) { return give_number(out, select_length(of(self))); }

static HRESULT put_select_length(object *self, VARIANT *value)
{
	int length = select_length(of(self));
	const int wanted = number_of(value, length);
	while (length > wanted && length > 0)
		node_remove(select_option(of(self), --length));
	for (; length < wanted && length < 10000; ++length) {
		node *const made = node_create(of(self)->page, NODE_ELEMENT, L"option");
		if (!made)
			break;
		node_insert(of(self), made, NULL);
		object_drop(&made->base);
	}
	return S_OK;
}

static HRESULT add_option(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const option = count ? node_of(args) : NULL;
	node *before = NULL;
	if (!is_tag(option, L"option") && !is_tag(option, L"optgroup"))
		return E_INVALIDARG;
	if (!is_missing(args, count, 1) && args[1].vt != VT_NULL)
		before = node_of(args + 1) ? node_of(args + 1) : select_option(of(self), number_of(args + 1, -1));
	node_insert(before ? before->parent : of(self), option, before);
	return S_OK;
}

static HRESULT remove_option(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const option = is_missing(args, count, 0) ? NULL : select_option(of(self), number_of(args, -1));
	if (option) {
		const int chosen = select_index(of(self)), index = number_of(args, -1);
		node_remove(option);
		if (of(self)->changed && index <= chosen)
			of(self)->chosen = index == chosen ? -1 : chosen - 1;
	}
	return S_OK;
}

static HRESULT select_item(object *self, VARIANT *args, int count, VARIANT *out)
{
	if (is_missing(args, count, 0))
		return E_INVALIDARG;
	if (args[0].vt == VT_BSTR) {
		node *one;
		for (one = of(self)->first; one; one = node_after(one, of(self)))
			if (is_tag(one, L"option") && ((attribute_of(one, L"id") && !lstrcmpiW(attribute_of(one, L"id"), args[0].bstrVal)) ||
				(attribute_of(one, L"name") && !lstrcmpiW(attribute_of(one, L"name"), args[0].bstrVal))))
				return give_node(out, one);
		return give_object(out, NULL);
	}
	return give_node(out, select_option(of(self), number_of(args, -1)));
}

static HRESULT select_tags(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : SysAllocString(L"");
	const HRESULT status = give_matches(out, of(self), match_tag, name, TRUE);
	SysFreeString(name);
	return status;
}

static HRESULT select_enumerate(object *self, VARIANT *out)
{
	const int length = select_length(of(self));
	VARIANT *const values = allocate((length + 1) * sizeof *values);
	int index;
	if (!values)
		return E_OUTOFMEMORY;
	for (index = 0; index < length; ++index)
		give_node(values + index, select_option(of(self), index));
	return give_enumerator(out, values, length);
}

const member select_members[] = {
	{L"type", get_type},
	{L"value", get_value, put_value},
	{L"options", get_options},
	{L"selectedIndex", get_index, put_index},
	{L"length", get_select_length, put_select_length},
	{L"add", .call = add_option},
	{L"remove", .call = remove_option},
	{L"item", .call = select_item},
	{L"tags", .call = select_tags},
	{L"_newEnum", select_enumerate},
	{L"form", get_form},
	{L"name", .attribute = L"name", .kind = AS_TEXT},
	{L"size", .attribute = L"size", .kind = AS_NUMBER},
	{L"multiple", .attribute = L"multiple", .kind = AS_FLAG},
	{0}};

static HRESULT get_option_text(object *self, VARIANT *out)
{
	builder text = {0};
	option_text(of(self), &text);
	out->vt = VT_BSTR;
	out->bstrVal = take_string(&text);
	return S_OK;
}

static HRESULT put_option_text(object *self, VARIANT *value) { return object_write_name(self, L"textContent", value); }
static HRESULT get_selected(object *self, VARIANT *out) { return give_flag(out, option_chosen(of(self))); }

static HRESULT put_selected(object *self, VARIANT *value)
{
	choose_option(of(self), flag_of(value));
	return S_OK;
}

static HRESULT get_option_index(object *self, VARIANT *out) { return give_number(out, option_index(of(self))); }

const member option_members[] = {
	{L"text", get_option_text, put_option_text},
	{L"value", get_value, put_value},
	{L"selected", get_selected, put_selected},
	{L"defaultSelected", .attribute = L"selected", .kind = AS_FLAG},
	{L"index", get_option_index},
	{L"form", get_form},
	{L"label", .attribute = L"label", .kind = AS_TEXT},
	{0}};

/* ---- forms as objects ---- */

static BOOL match_field(const node *one, const WCHAR *what)
{
	return one->type == NODE_ELEMENT && ((one->tag->flags & TAG_FIELD && !has_type(one, L"image")) || is_tag(one, L"fieldset") || is_tag(one, L"object"));
}

static HRESULT form_elements(object *self, VARIANT *out) { return give_matches(out, of(self), match_field, NULL, TRUE); }

static HRESULT form_length(object *self, VARIANT *out)
{
	node *one;
	int count = 0;
	for (one = of(self)->first; one; one = node_after(one, of(self)))
		count += match_field(one, NULL);
	return give_number(out, count);
}

/* What the collection of the fields has, for a form that is asked itself. */
static HRESULT form_call(object *self, const WCHAR *name, VARIANT *args, int count, VARIANT *out)
{
	VARIANT list;
	HRESULT status = form_elements(self, &list);
	if (SUCCEEDED(status)) {
		status = object_call(object_from((IUnknown *)list.pdispVal), member_index(name, TRUE), args, count, out);
		VariantClear(&list);
	}
	return status;
}

/* form.name and form[0] are the fields, and list[0] is an option. */
BOOL find_form_field(object *self, const WCHAR *name, VARIANT *out)
{
	VARIANT list;
	object *fields;
	BOOL found;
	if (FAILED(form_elements(self, &list)))
		return FALSE;
	fields = object_from((IUnknown *)list.pdispVal);
	found = fields->kind->find(fields, name, out);
	VariantClear(&list);
	return found;
}

BOOL find_option(object *self, const WCHAR *name, VARIANT *out)
{
	node *const option = *name && !name[StrSpnW(name, L"0123456789")] ? select_option(of(self), StrToIntW(name)) : NULL;
	return option && SUCCEEDED(give_node(out, option));
}

static HRESULT form_item(object *self, VARIANT *args, int count, VARIANT *out) { return form_call(self, L"item", args, count, out); }
static HRESULT form_tags(object *self, VARIANT *args, int count, VARIANT *out) { return form_call(self, L"tags", args, count, out); }

static HRESULT form_enumerate(object *self, VARIANT *out)
{
	VARIANT list;
	HRESULT status = form_elements(self, &list);
	if (SUCCEEDED(status)) {
		status = object_read_name(object_from((IUnknown *)list.pdispVal), L"_newEnum", out);
		VariantClear(&list);
	}
	return status;
}

static HRESULT form_submit(object *self, VARIANT *args, int count, VARIANT *out)
{
	submit_form(of(self), NULL);
	return S_OK;
}

static HRESULT form_reset(object *self, VARIANT *args, int count, VARIANT *out)
{
	reset_form(of(self));
	return S_OK;
}

static HRESULT form_method(object *self, VARIANT *out)
{
	const WCHAR *const method = attribute_of(of(self), L"method");
	return give_text(out, method && !lstrcmpiW(method, L"post") ? L"post" : L"get");
}

static HRESULT put_form_method(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	set_attribute(of(self), L"method", text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT form_encoding(object *self, VARIANT *out)
{
	const WCHAR *const encoding = attribute_of(of(self), L"enctype");
	return give_text(out, encoding ? encoding : L"application/x-www-form-urlencoded");
}

static HRESULT put_form_encoding(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	set_attribute(of(self), L"enctype", text);
	SysFreeString(text);
	return S_OK;
}

const member form_members[] = {
	{L"action", .attribute = L"action", .kind = AS_TEXT},
	{L"method", form_method, put_form_method},
	{L"encoding", form_encoding, put_form_encoding},
	{L"enctype", form_encoding, put_form_encoding},
	{L"target", .attribute = L"target", .kind = AS_TEXT},
	{L"name", .attribute = L"name", .kind = AS_TEXT},
	{L"acceptCharset", .attribute = L"accept-charset", .kind = AS_TEXT},
	{L"elements", form_elements},
	{L"length", form_length},
	{L"item", .call = form_item},
	{L"tags", .call = form_tags},
	{L"_newEnum", form_enumerate},
	{L"submit", .call = form_submit},
	{L"reset", .call = form_reset},
	{0}};
