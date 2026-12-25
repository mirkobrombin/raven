/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* raven-html: the painting litehtml leaves to its container, done with GDI. */
#ifndef RAVEN_HTML_PAINT_H
#define RAVEN_HTML_PAINT_H

#include <litehtml.h>
#include <map>
#include <string>
#include <vector>
#include "html.h"

struct page_font {
	HFONT handle;
	int weight;
	bool italic;
	std::string family;
};

std::wstring widen(const char *text);
std::string narrow(const std::wstring &text);

class painter : public litehtml::document_container {
public:
	painter(const html_host &host, int width, int height);
	~painter();
	painter(const painter &) = delete;
	painter &operator=(const painter &) = delete;

	const html_host host;
	int width, height;
	/* The device of the painting that is going on; clips come without one. */
	HDC target = nullptr;

	litehtml::uint_ptr create_font(const litehtml::font_description &wanted, const litehtml::document *page, litehtml::font_metrics *metrics) override;
	void delete_font(litehtml::uint_ptr font) override;
	litehtml::pixel_t text_width(const char *text, litehtml::uint_ptr font) override;
	void draw_text(litehtml::uint_ptr dc, const char *text, litehtml::uint_ptr font, litehtml::web_color color, const litehtml::position &place) override;
	litehtml::pixel_t pt_to_px(float points) const override;
	litehtml::pixel_t get_default_font_size() const override;
	const char *get_default_font_name() const override;
	void draw_list_marker(litehtml::uint_ptr dc, const litehtml::list_marker &marker) override;
	void load_image(const char *address, const char *base, bool redraw) override;
	void get_image_size(const char *address, const char *base, litehtml::size &size) override;
	void draw_image(litehtml::uint_ptr dc, const litehtml::background_layer &layer, const std::string &address, const std::string &base) override;
	void draw_solid_fill(litehtml::uint_ptr dc, const litehtml::background_layer &layer, const litehtml::web_color &color) override;
	void draw_linear_gradient(litehtml::uint_ptr dc, const litehtml::background_layer &layer,
		const litehtml::background_layer::linear_gradient &gradient) override;
	void draw_radial_gradient(litehtml::uint_ptr dc, const litehtml::background_layer &layer,
		const litehtml::background_layer::radial_gradient &gradient) override;
	void draw_conic_gradient(litehtml::uint_ptr dc, const litehtml::background_layer &layer,
		const litehtml::background_layer::conic_gradient &gradient) override;
	void draw_borders(litehtml::uint_ptr dc, const litehtml::borders &borders, const litehtml::position &place, bool root) override;
	void set_caption(const char *text) override;
	void set_base_url(const char *address) override;
	void link(const std::shared_ptr<litehtml::document> &page, const litehtml::element::ptr &element) override;
	void on_anchor_click(const char *address, const litehtml::element::ptr &element) override;
	void on_mouse_event(const litehtml::element::ptr &element, litehtml::mouse_event event) override;
	void set_cursor(const char *cursor) override;
	void transform_text(litehtml::string &text, litehtml::text_transform how) override;
	void import_css(litehtml::string &text, const litehtml::string &address, litehtml::string &base) override;
	void set_clip(const litehtml::position &place, const litehtml::border_radiuses &radius) override;
	void del_clip() override;
	void get_viewport(litehtml::position &viewport) const override;
	litehtml::element::ptr create_element(const char *tag, const litehtml::string_map &attributes, const std::shared_ptr<litehtml::document> &page) override;
	void get_media_features(litehtml::media_features &media) const override;
	void get_language(litehtml::string &language, litehtml::string &culture) const override;
	litehtml::string resolve_color(const litehtml::string &name) const override;

private:
	template <typename place_of> void shade(HDC dc, const litehtml::background_layer &layer, const litehtml::background_layer::gradient_base &gradient,
		const place_of &at);

	/* Texts are measured without a window. */
	HDC measure;
	std::string base;
	std::map<std::wstring, bool> families;
};

RECT box_of(const litehtml::position &place);

#endif
