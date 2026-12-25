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
