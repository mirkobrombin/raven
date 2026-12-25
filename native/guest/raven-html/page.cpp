/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* raven-html: pages of markup, laid out by litehtml and painted by the painter. */
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include "paint.h"
#include <litehtml/render_image.h>

using namespace litehtml;

struct html_page {
	html_page(const html_host &host, int width, int height) : view(host, width, height) {}

	/* The document goes before the painter, which frees its fonts. */
	painter view;
	document::ptr document;
	std::vector<element::ptr> nodes;
};

static int number_of(const element *one)
{
	const char *const text = one->get_attr(HTML_NODE);
	return text ? atoi(text) : -1;
}

/* An element that the library over this one draws: a field, a list, an object. */
class part : public html_tag {
public:
	explicit part(const document::ptr &page) : html_tag(page) { m_css.set_display(display_inline_block); }

	bool is_replaced() const override { return true; }

	void parse_attributes() override
	{
		html_tag::parse_attributes();
		if (const char *const text = get_attr("width"))
			map_to_dimension_property(_width_, text);
		if (const char *const text = get_attr("height"))
			map_to_dimension_property(_height_, text);
	}

	void get_content_size(size &size, pixel_t) override
	{
		const auto &host = static_cast<painter *>(get_document()->container())->host;
		SIZE own = {};
		if (host.part_size)
			host.part_size(host.context, number_of(this), &own);
		size.width = pixel_t(own.cx);
		size.height = pixel_t(own.cy);
	}

	void draw(uint_ptr dc, pixel_t x, pixel_t y, const position *clip, const std::shared_ptr<render_item> &item) override
	{
		html_tag::draw(dc, x, y, clip, item);
		const auto &host = static_cast<painter *>(get_document()->container())->host;
		position place = item->pos();
		place.x += x;
		place.y += y;
		const RECT box = box_of(place);
		if (host.part_draw && place.does_intersect(clip) && css().get_visibility() == visibility_visible)
			host.part_draw(host.context, number_of(this), reinterpret_cast<HDC>(dc), &box);
	}

	std::shared_ptr<render_item> create_render_item(const std::shared_ptr<render_item> &parent) override
	{
		auto made = std::make_shared<render_item_image>(shared_from_this());
		made->parent(parent);
		return made;
	}
};

element::ptr painter::create_element(const char *tag, const string_map &attributes, const document::ptr &page)
{
	static const char *const parts[] = {"input", "select", "textarea", "object", "embed", "iframe", "applet"};
	const auto type = attributes.find("type");
	if (!strcmp(tag, "input") && type != attributes.end() && !t_strcasecmp(type->second.c_str(), "hidden"))
		return nullptr;
	for (const char *one : parts)
		if (!strcmp(tag, one))
			return std::make_shared<part>(page);
	return nullptr;
}

/* What browsers of the time had beyond litehtml's own rules. */
static const char browser_styles[] = R"(
a:link { cursor: pointer }
a:not([href]) { color: inherit; text-decoration: none; cursor: inherit }
html { overflow: auto }
input, select, textarea, button { font-family: Arial; font-size: 13.333px; vertical-align: baseline; margin: 1px }
input[type=image] { margin: 0 }
textarea { font-family: Courier New }
button { background-color: ButtonFace; color: ButtonText; border: 2px outset ButtonHighlight; padding: 1px 6px; text-align: center; cursor: default }
fieldset { display: block; margin: 0 2px; border: 2px groove ThreeDHighlight; padding: 5px 12px 10px 12px }
legend { display: block; padding: 0 2px }
iframe { border: 2px inset ThreeDHighlight }
iframe[frameborder="0"], iframe[frameborder=no] { border: none }
noscript, noframes, template, param, area, map, datalist, frameset, base, basefont, bgsound, xml { display: none }
nobr { white-space: nowrap }
big { font-size: larger } small { font-size: smaller }
dfn, var, address { font-style: italic } address { display: block }
main, details, summary { display: block }
[align=center] { text-align: center } [align=right] { text-align: right } [align=left] { text-align: left }
acronym[title], abbr[title] { border-bottom: 1px dotted }
)";

static void collect(html_page &page, const element::ptr &one)
{
	const int number = number_of(one.get());
	if (number >= 0) {
		if (page.nodes.size() <= size_t(number))
			page.nodes.resize(size_t(number) + 1);
		page.nodes[size_t(number)] = one;
	}
	for (const auto &child : one->children())
		collect(page, child);
}

static element::ptr find(html_page *page, int node)
{
	return page && node >= 0 && size_t(node) < page->nodes.size() ? page->nodes[size_t(node)] : nullptr;
}

/* No exception leaves the library: what fails leaves the page as it was. */
template <typename work_of, typename value_of> static value_of guarded(value_of otherwise, const work_of &work)
{
	try {
		return work();
	} catch (const std::exception &) {
		return otherwise;
	}
}

html_page *html_make(const char *markup, const char *styles, const html_host *host, int width, int height)
{
	return guarded(static_cast<html_page *>(nullptr), [&]() -> html_page * {
		auto page = std::make_unique<html_page>(*host, width, height);
		std::string own = std::string(master_css) + browser_styles;
		if (styles)
			own += styles;
		page->document = document::createFromString(estring(markup, encoding::utf_8), &page->view, own);
		if (page->document->root())
			collect(*page, page->document->root());
		return page.release();
	});
}

void html_free(html_page *page)
{
	if (page) {
		page->nodes.clear();
		page->document.reset();
	}
	delete page;
}

void html_layout(html_page *page, int width, int height, SIZE *size)
{
	guarded(false, [&] {
		const bool resized = page->view.width != width || page->view.height != height;
		page->view.width = width;
		page->view.height = height;
		if (resized)
			page->document->media_changed();
		page->document->render(pixel_t(width));
		if (size) {
			size->cx = LONG(std::ceil(page->document->width()));
			size->cy = LONG(std::ceil(page->document->height()));
		}
		return true;
	});
}

void html_draw(html_page *page, HDC dc, int x, int y, const RECT *clip)
{
	guarded(false, [&] {
		const position seen(pixel_t(clip->left), pixel_t(clip->top), pixel_t(clip->right - clip->left), pixel_t(clip->bottom - clip->top));
		page->view.target = dc;
		page->document->draw(reinterpret_cast<uint_ptr>(dc), pixel_t(x), pixel_t(y), &seen);
		page->view.target = nullptr;
		return true;
	});
}

int html_at(html_page *page, int x, int y)
{
	return guarded(-1, [&] {
		const auto top = page->document->root_render();
		auto one = top ? top->get_element_by_point(pixel_t(x), pixel_t(y), pixel_t(x), pixel_t(y), nullptr) : nullptr;
		while (one && number_of(one.get()) < 0)
			one = one->parent();
		return one ? number_of(one.get()) : -1;
	});
}

static void join(position &whole, bool &found, const position &one)
{
	if (!found) {
		whole = one;
	} else {
		const auto left = std::min(whole.x, one.x), top = std::min(whole.y, one.y);
		whole = position(left, top, std::max(whole.right(), one.right()) - left, std::max(whole.bottom(), one.bottom()) - top);
	}
	found = true;
}

static bool place_of(const element::ptr &one, bool inner, position &place)
{
	bool found = false;
	one->run_on_renderers([&](const std::shared_ptr<render_item> &item) {
		position own = item->get_placement();
		if (one->css().get_display() == display_inline && !one->is_replaced()) {
			/* The lines of an inline element are kept from its parent's place. */
			position::vector lines;
			item->get_inline_boxes(lines);
			const auto parent = item->parent();
			const position from = parent ? parent->get_placement() : position();
			for (auto line : lines) {
				line.x += from.x;
				line.y += from.y;
				join(place, found, line);
			}
		} else {
			if (!inner) {
				own += item->get_paddings();
				own += item->get_borders();
			}
			join(place, found, own);
		}
		return true;
	});
	return found;
}

BOOL html_box(html_page *page, int node, BOOL inner, RECT *box)
{
	return guarded(FALSE, [&]() -> BOOL {
		const auto one = find(page, node);
		position place;
		if (!one || !place_of(one, inner, place))
			return FALSE;
		*box = box_of(place);
		return TRUE;
	});
}

BOOL html_hover(html_page *page, int x, int y)
{
	return guarded(FALSE, [&]() -> BOOL {
		position::vector changed;
		return x < 0 && y < 0 ? page->document->on_mouse_leave(changed)
							  : page->document->on_mouse_over(pixel_t(x), pixel_t(y), pixel_t(x), pixel_t(y), changed);
	});
}

HFONT html_font(html_page *page, int node, COLORREF *color)
{
	const auto one = find(page, node);
	if (!one || !one->css().get_font())
		return nullptr;
	const auto &ink = one->css().get_color();
	if (color)
		*color = RGB(ink.red, ink.green, ink.blue);
	return reinterpret_cast<page_font *>(one->css().get_font())->handle;
}

/* ---- computed styles ---- */

static std::string pixels(float value)
{
	char text[32];
	const long hundredths = std::lround(value * 100);
	if (hundredths % 100)
		wsprintfA(text, "%s%ld.%02ldpx", hundredths < 0 ? "-" : "", std::labs(hundredths) / 100, std::labs(hundredths) % 100);
	else
		wsprintfA(text, "%ldpx", hundredths / 100);
	return text;
}

static std::string color_text(const web_color &color)
{
	char text[16];
	if (!color.alpha)
		return "transparent";
	wsprintfA(text, "#%02x%02x%02x", color.red, color.green, color.blue);
	return text;
}

static std::string length_text(const css_length &length, const char *otherwise)
{
	if (length.is_predefined())
		return otherwise;
	return length.units() == css_units_px ? pixels(length.val()) : length.to_string();
}

static bool computed(const element::ptr &one, const std::string &name, std::string &out)
{
	const auto &css = one->css();
	const auto *const font = reinterpret_cast<const page_font *>(css.get_font());
	const auto border = [&](const css_border &side, const std::string &what) {
		if (what == "width")
			out = side.style == border_style_none ? "0px" : pixels(side.width.val());
		else if (what == "style")
			out = index_value(side.style, border_style_strings);
		else if (what == "color")
			out = color_text(side.color);
		else
			return false;
		return true;
	};
	const auto sides = [&](const std::string &rest, const css_margins &all) {
		const css_length *const side = rest == "-left" ? &all.left : rest == "-right" ? &all.right : rest == "-top" ? &all.top : rest == "-bottom" ? &all.bottom
			: nullptr;
		if (side)
			out = length_text(*side, "auto");
		return side != nullptr;
	};
	if (name == "display")
		out = index_value(css.get_display(), style_display_strings);
	else if (name == "color")
		out = color_text(css.get_color());
	else if (name == "background-color")
		out = color_text(css.get_bg().m_color);
	else if (name == "font-size")
		out = pixels(css.get_font_size());
	else if (name == "font-family")
		out = font ? font->family : "";
	else if (name == "font-weight")
		out = std::to_string(font ? font->weight : 400);
	else if (name == "font-style")
		out = font && font->italic ? "italic" : "normal";
	else if (name == "text-align")
		out = index_value(css.get_text_align(), text_align_strings);
	else if (name == "text-transform")
		out = index_value(css.get_text_transform(), text_transform_strings);
	else if (name == "white-space")
		out = index_value(css.get_white_space(), white_space_strings);
	else if (name == "vertical-align")
		out = index_value(css.get_vertical_align(), vertical_align_strings);
	else if (name == "visibility")
		out = index_value(css.get_visibility(), visibility_strings);
	else if (name == "position")
		out = index_value(css.get_position(), element_position_strings);
	else if (name == "float" || name == "style-float")
		out = index_value(css.get_float(), element_float_strings);
	else if (name == "clear")
		out = index_value(css.get_clear(), element_clear_strings);
	else if (name == "overflow" || name == "overflow-x" || name == "overflow-y")
		out = index_value(css.get_overflow(), overflow_strings);
	else if (name == "cursor")
		out = css.get_cursor();
	else if (name == "z-index")
		out = std::to_string(css.get_z_index());
	else if (name == "width")
		out = length_text(css.get_width(), "auto");
	else if (name == "height")
		out = length_text(css.get_height(), "auto");
	else if (name == "line-height")
		out = pixels(css.line_height().computed_value);
	else if (name == "left")
		out = length_text(css.get_offsets().left, "auto");
	else if (name == "right")
		out = length_text(css.get_offsets().right, "auto");
	else if (name == "top")
		out = length_text(css.get_offsets().top, "auto");
	else if (name == "bottom")
		out = length_text(css.get_offsets().bottom, "auto");
	else if (!name.compare(0, 6, "margin"))
		return sides(name.substr(6), css.get_margins());
	else if (!name.compare(0, 7, "padding"))
		return sides(name.substr(7), css.get_padding());
	else if (!name.compare(0, 11, "border-left"))
		return name.size() > 12 && border(css.get_borders().left, name.substr(12));
	else if (!name.compare(0, 12, "border-right"))
		return name.size() > 13 && border(css.get_borders().right, name.substr(13));
	else if (!name.compare(0, 10, "border-top"))
		return name.size() > 11 && border(css.get_borders().top, name.substr(11));
	else if (!name.compare(0, 13, "border-bottom"))
		return name.size() > 14 && border(css.get_borders().bottom, name.substr(14));
	else
		return false;
	return true;
}

BOOL html_computed(html_page *page, int node, const char *property, char *out, size_t room)
{
	return guarded(FALSE, [&]() -> BOOL {
		const auto one = find(page, node);
		std::string text;
		if (!one || !room || !computed(one, property, text))
			return FALSE;
		lstrcpynA(out, text.c_str(), int(room));
		return TRUE;
	});
}

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
