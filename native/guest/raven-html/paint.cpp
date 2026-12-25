/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* raven-html: the painting litehtml leaves to its container, done with GDI. */
#include <algorithm>
#include <cmath>
#include "paint.h"

using namespace litehtml;

std::wstring widen(const char *text)
{
	const int length = text ? MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0) : 0;
	std::wstring made(length > 0 ? length - 1 : 0, L'\0');
	if (length > 1)
		MultiByteToWideChar(CP_UTF8, 0, text, -1, made.data(), length);
	return made;
}

std::string narrow(const std::wstring &text)
{
	const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
	std::string made(length, '\0');
	WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), made.data(), length, nullptr, nullptr);
	return made;
}

RECT box_of(const position &place)
{
	const LONG left = std::lround(place.x), top = std::lround(place.y);
	return {left, top, LONG(std::lround(place.x + place.width)), LONG(std::lround(place.y + place.height))};
}

static COLORREF plain(const web_color &color) { return RGB(color.red, color.green, color.blue); }

static bool is_empty(const RECT &box) { return box.right <= box.left || box.bottom <= box.top; }

painter::painter(const html_host &host, int width, int height) : host(host), width(width), height(height), measure(CreateCompatibleDC(nullptr)) {}

painter::~painter() { DeleteDC(measure); }

/* ---- text ---- */

static int CALLBACK found_family(const LOGFONTW *, const TEXTMETRICW *, DWORD, LPARAM found)
{
	*reinterpret_cast<bool *>(found) = true;
	return 0;
}

uint_ptr painter::create_font(const font_description &wanted, const document *, font_metrics *metrics)
{
	LOGFONTW font = {};
	font.lfHeight = -std::max(1L, std::lround(wanted.size));
	font.lfWeight = wanted.weight;
	font.lfItalic = wanted.style == font_style_italic;
	font.lfUnderline = (wanted.decoration_line & text_decoration_line_underline) != 0;
	font.lfStrikeOut = (wanted.decoration_line & text_decoration_line_line_through) != 0;
	font.lfCharSet = DEFAULT_CHARSET;
	font.lfQuality = DEFAULT_QUALITY;
	/* The first family of the list that is there. */
	string_vector names;
	split_string(wanted.family, names, ",");
	for (auto &name : names) {
		trim(name, " \t\r\n\"'");
		std::wstring family = widen(name.c_str());
		if (!lstrcmpiW(family.c_str(), L"serif"))
			family = L"Times New Roman";
		else if (!lstrcmpiW(family.c_str(), L"sans-serif") || !lstrcmpiW(family.c_str(), L"system-ui"))
			family = L"Arial";
		else if (!lstrcmpiW(family.c_str(), L"monospace"))
			family = L"Courier New";
		else if (!lstrcmpiW(family.c_str(), L"cursive"))
			family = L"Comic Sans MS";
		else if (!lstrcmpiW(family.c_str(), L"fantasy"))
			family = L"Impact";
		if (family.empty() || family.size() >= LF_FACESIZE)
			continue;
		lstrcpyW(font.lfFaceName, family.c_str());
		const auto known = families.find(family);
		bool there = known != families.end() && known->second;
		if (known == families.end()) {
			LOGFONTW asked = {};
			asked.lfCharSet = DEFAULT_CHARSET;
			lstrcpyW(asked.lfFaceName, family.c_str());
			EnumFontFamiliesExW(measure, &asked, found_family, reinterpret_cast<LPARAM>(&there), 0);
			families[family] = there;
		}
		if (there)
			break;
	}
	auto *const made = new page_font;
	made->handle = CreateFontIndirectW(&font);
	const HGDIOBJ old = SelectObject(measure, made->handle);
	TEXTMETRICW text = {};
	SIZE zero = {}, cross = {};
	GetTextMetricsW(measure, &text);
	GetTextExtentPoint32W(measure, L"0", 1, &zero);
	GLYPHMETRICS glyph = {};
	static const MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
	cross.cy = GetGlyphOutlineW(measure, L'x', GGO_METRICS, &glyph, 0, nullptr, &same) == GDI_ERROR ? text.tmAscent / 2 : LONG(glyph.gmBlackBoxY);
	SelectObject(measure, old);
	made->weight = wanted.weight;
	made->italic = font.lfItalic;
	made->family = wanted.family;
	if (metrics) {
		metrics->font_size = wanted.size;
		metrics->height = pixel_t(text.tmHeight);
		metrics->ascent = pixel_t(text.tmAscent);
		metrics->descent = pixel_t(text.tmDescent);
		metrics->x_height = pixel_t(cross.cy);
		metrics->ch_width = pixel_t(zero.cx);
		metrics->draw_spaces = font.lfUnderline || font.lfStrikeOut;
		metrics->sub_shift = wanted.size / 5;
		metrics->super_shift = wanted.size / 3;
	}
	return reinterpret_cast<uint_ptr>(made);
}

void painter::delete_font(uint_ptr font)
{
	auto *const gone = reinterpret_cast<page_font *>(font);
	if (gone)
		DeleteObject(gone->handle);
	delete gone;
}

pixel_t painter::text_width(const char *text, uint_ptr font)
{
	const auto wide = widen(text);
	SIZE size = {};
	const HGDIOBJ old = SelectObject(measure, reinterpret_cast<page_font *>(font)->handle);
	GetTextExtentPoint32W(measure, wide.c_str(), int(wide.size()), &size);
	SelectObject(measure, old);
	return pixel_t(size.cx);
}

void painter::draw_text(uint_ptr dc, const char *text, uint_ptr font, web_color color, const position &place)
{
	const HDC to = reinterpret_cast<HDC>(dc);
	const auto wide = widen(text);
	const RECT box = box_of(place);
	const HGDIOBJ old = SelectObject(to, reinterpret_cast<page_font *>(font)->handle);
	const COLORREF was = SetTextColor(to, plain(color));
	const int mode = SetBkMode(to, TRANSPARENT);
	const UINT align = SetTextAlign(to, TA_LEFT | TA_TOP);
	if (color.alpha)
		ExtTextOutW(to, box.left, box.top, 0, nullptr, wide.c_str(), UINT(wide.size()), nullptr);
	SetTextAlign(to, align);
	SetBkMode(to, mode);
	SetTextColor(to, was);
	SelectObject(to, old);
}

pixel_t painter::pt_to_px(float points) const { return points * 96 / 72; }

pixel_t painter::get_default_font_size() const { return 16; }

const char *painter::get_default_font_name() const { return "Times New Roman"; }

void painter::transform_text(string &text, text_transform how)
{
	auto wide = widen(text.c_str());
	if (wide.empty())
		return;
	if (how == text_transform_uppercase)
		CharUpperBuffW(wide.data(), DWORD(wide.size()));
	else if (how == text_transform_lowercase)
		CharLowerBuffW(wide.data(), DWORD(wide.size()));
	else if (how == text_transform_capitalize)
		CharUpperBuffW(wide.data(), 1);
	else
		return;
	text = narrow(wide);
}

/* ---- boxes ---- */

static bool is_round(const border_radiuses &radius)
{
	return radius.top_left_x > 0 || radius.top_right_x > 0 || radius.bottom_left_x > 0 || radius.bottom_right_x > 0;
}

/* A box with its corners cut to quarters of ellipses. */
static HRGN round_region(const RECT &box, const border_radiuses &radius)
{
	const HRGN whole = CreateRectRgnIndirect(&box);
	const auto cut = [&](pixel_t across, pixel_t down, bool right, bool bottom) {
		const int x = int(std::lround(across)), y = int(std::lround(down));
		if (x <= 0 || y <= 0)
			return;
		const int left = right ? box.right - x : box.left, top = bottom ? box.bottom - y : box.top;
		const HRGN corner = CreateRectRgn(left, top, left + x, top + y);
		const int round_left = right ? box.right - 2 * x : box.left, round_top = bottom ? box.bottom - 2 * y : box.top;
		const HRGN curve = CreateEllipticRgn(round_left, round_top, round_left + 2 * x + 1, round_top + 2 * y + 1);
		CombineRgn(corner, corner, curve, RGN_DIFF);
		CombineRgn(whole, whole, corner, RGN_DIFF);
		DeleteObject(curve);
		DeleteObject(corner);
	};
	cut(radius.top_left_x, radius.top_left_y, false, false);
	cut(radius.top_right_x, radius.top_right_y, true, false);
	cut(radius.bottom_left_x, radius.bottom_left_y, false, true);
	cut(radius.bottom_right_x, radius.bottom_right_y, true, true);
	return whole;
}

/* Keeps what is drawn within a layer's boxes until it goes. */
class layer_clip {
public:
	layer_clip(HDC dc, const background_layer &layer) : dc(dc), state(SaveDC(dc))
	{
		const RECT clip = box_of(layer.clip_box), border = box_of(layer.border_box);
		IntersectClipRect(dc, clip.left, clip.top, clip.right, clip.bottom);
		if (is_round(layer.border_radius)) {
			const HRGN region = round_region(border, layer.border_radius);
			ExtSelectClipRgn(dc, region, RGN_AND);
			DeleteObject(region);
		} else {
			IntersectClipRect(dc, border.left, border.top, border.right, border.bottom);
		}
	}
	~layer_clip() { RestoreDC(dc, state); }
	layer_clip(const layer_clip &) = delete;
	layer_clip &operator=(const layer_clip &) = delete;

private:
	const HDC dc;
	const int state;
};

static void fill(HDC dc, const RECT &box, const web_color &color)
{
	if (is_empty(box) || !color.alpha)
		return;
	if (color.alpha == 255) {
		const COLORREF was = SetBkColor(dc, plain(color));
		ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &box, nullptr, 0, nullptr);
		SetBkColor(dc, was);
		return;
	}
	const HDC memory = CreateCompatibleDC(dc);
	BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), 1, 1, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {}};
	void *bits = nullptr;
	const HBITMAP one = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
	if (one) {
		const HGDIOBJ old = SelectObject(memory, one);
		*static_cast<DWORD *>(bits) = DWORD(color.red) << 16 | DWORD(color.green) << 8 | color.blue;
		const BLENDFUNCTION blend = {AC_SRC_OVER, 0, color.alpha, 0};
		AlphaBlend(dc, box.left, box.top, box.right - box.left, box.bottom - box.top, memory, 0, 0, 1, 1, blend);
		SelectObject(memory, old);
		DeleteObject(one);
	}
	DeleteDC(memory);
}

void painter::draw_solid_fill(uint_ptr dc, const background_layer &layer, const web_color &color)
{
	const layer_clip clip(reinterpret_cast<HDC>(dc), layer);
	fill(reinterpret_cast<HDC>(dc), box_of(layer.clip_box), color);
}

void painter::draw_image(uint_ptr dc, const background_layer &layer, const std::string &address, const std::string &from)
{
	const HDC to = reinterpret_cast<HDC>(dc);
	const RECT clip = box_of(layer.clip_box), first = box_of(layer.origin_box);
	const LONG across = first.right - first.left, down = first.bottom - first.top;
	RECT seen;
	if (address.empty() || is_empty(first) || !host.picture_draw)
		return;
	const layer_clip kept(to, layer);
	if (GetClipBox(to, &seen) == NULLREGION || !IntersectRect(&seen, &seen, &clip))
		return;
	const bool columns = layer.repeat == background_repeat_repeat || layer.repeat == background_repeat_repeat_x;
	const bool rows = layer.repeat == background_repeat_repeat || layer.repeat == background_repeat_repeat_y;
	const auto start = [](LONG from, LONG step, LONG edge) { return from > edge ? from - (from - edge + step - 1) / step * step : from + (edge - from) / step * step; };
	const LONG left = columns ? start(first.left, across, seen.left) : first.left, top = rows ? start(first.top, down, seen.top) : first.top;
	for (LONG y = top; y < seen.bottom; y += down) {
		for (LONG x = left; x < seen.right; x += across) {
			const RECT box = {x, y, x + across, y + down};
			host.picture_draw(host.context, address.c_str(), from.c_str(), to, &box);
			if (!columns)
				break;
		}
		if (!rows)
			break;
	}
}

/* Fills a layer pixel by pixel, each with the colour of the gradient at the offset its place has. */
template <typename place_of> void painter::shade(HDC dc, const background_layer &layer, const background_layer::gradient_base &gradient, const place_of &at)
{
	const layer_clip clip(dc, layer);
	RECT box, seen;
	const RECT whole = box_of(layer.clip_box);
	const auto &points = gradient.color_points;
	if (points.empty() || GetClipBox(dc, &seen) == NULLREGION || !IntersectRect(&box, &whole, &seen))
		return;
	const int across = box.right - box.left, down = box.bottom - box.top;
	const HDC memory = CreateCompatibleDC(dc);
	BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), across, -down, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {}};
	void *bits = nullptr;
	const HBITMAP made = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
	if (made) {
		auto *pixel = static_cast<DWORD *>(bits);
		for (int y = 0; y < down; ++y)
			for (int x = 0; x < across; ++x) {
				const float offset = at(float(box.left + x) + 0.5f, float(box.top + y) + 0.5f);
				size_t next = 0;
				while (next < points.size() && points[next].offset <= offset)
					++next;
				const auto &low = points[next ? next - 1 : 0], &high = points[std::min(next, points.size() - 1)];
				const float span = high.offset - low.offset, part = span > 0 ? std::clamp((offset - low.offset) / span, 0.0f, 1.0f) : 0;
				const float alpha = float(low.color.alpha) + float(high.color.alpha - low.color.alpha) * part;
				const auto mix = [&](litehtml::byte from, litehtml::byte to) {
					return DWORD((float(from) + float(to - from) * part) * alpha / 255 + 0.5f);
				};
				*pixel++ = DWORD(alpha + 0.5f) << 24 | mix(low.color.red, high.color.red) << 16 | mix(low.color.green, high.color.green) << 8 |
					mix(low.color.blue, high.color.blue);
			}
		const HGDIOBJ old = SelectObject(memory, made);
		const BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
		AlphaBlend(dc, box.left, box.top, across, down, memory, 0, 0, across, down, blend);
		SelectObject(memory, old);
		DeleteObject(made);
	}
	DeleteDC(memory);
}

void painter::draw_linear_gradient(uint_ptr dc, const background_layer &layer, const background_layer::linear_gradient &gradient)
{
	const float across = gradient.end.x - gradient.start.x, down = gradient.end.y - gradient.start.y, length = across * across + down * down;
	shade(reinterpret_cast<HDC>(dc), layer, gradient, [&](float x, float y) {
		return length > 0 ? ((x - gradient.start.x) * across + (y - gradient.start.y) * down) / length : 0;
	});
}

void painter::draw_radial_gradient(uint_ptr dc, const background_layer &layer, const background_layer::radial_gradient &gradient)
{
	const float across = std::max(gradient.radius.x, 0.01f), down = std::max(gradient.radius.y, 0.01f);
	shade(reinterpret_cast<HDC>(dc), layer, gradient, [&](float x, float y) {
		return std::hypot((x - gradient.position.x) / across, (y - gradient.position.y) / down);
	});
}

void painter::draw_conic_gradient(uint_ptr dc, const background_layer &layer, const background_layer::conic_gradient &gradient)
{
	shade(reinterpret_cast<HDC>(dc), layer, gradient, [&](float x, float y) {
		const float turn = std::atan2(x - gradient.position.x, gradient.position.y - y) / 6.2831853f - gradient.angle / 360;
		return turn - std::floor(turn);
	});
}

/* ---- borders ---- */

static web_color shaded(const web_color &color, bool dark)
{
	const auto half = [](litehtml::byte part) { return litehtml::byte(part / 2); };
	/* Black has no darker shade, so its light side is made lighter. */
	if (color.red + color.green + color.blue < 96)
		return dark ? color : web_color(160, 160, 160, color.alpha);
	return dark ? web_color(half(color.red), half(color.green), half(color.blue), color.alpha) : color;
}

/* One side of a frame between two boxes: a strip whose ends are cut along the corners. */
static void draw_strip(HDC dc, const RECT &outer, const RECT &inner, int side, const web_color &color)
{
	const POINT corners[4][4] = {
		{{outer.left, outer.top}, {outer.right, outer.top}, {inner.right, inner.top}, {inner.left, inner.top}},
		{{outer.right, outer.top}, {outer.right, outer.bottom}, {inner.right, inner.bottom}, {inner.right, inner.top}},
		{{outer.right, outer.bottom}, {outer.left, outer.bottom}, {inner.left, inner.bottom}, {inner.right, inner.bottom}},
		{{outer.left, outer.bottom}, {outer.left, outer.top}, {inner.left, inner.top}, {inner.left, inner.bottom}},
	};
	const HRGN region = CreatePolygonRgn(corners[side], 4, WINDING);
	const HBRUSH brush = CreateSolidBrush(plain(color));
	if (color.alpha)
		FillRgn(dc, region, brush);
	DeleteObject(brush);
	DeleteObject(region);
}

static void draw_dashes(HDC dc, const RECT &strip, bool along, bool dotted, const web_color &color)
{
	const LONG thick = along ? strip.bottom - strip.top : strip.right - strip.left, piece = dotted ? thick : thick * 3;
	const LONG from = along ? strip.left : strip.top, to = along ? strip.right : strip.bottom;
	for (LONG at = from; at < to; at += piece * 2) {
		const LONG end = std::min(at + piece, to);
		fill(dc, along ? RECT{at, strip.top, end, strip.bottom} : RECT{strip.left, at, strip.right, end}, color);
	}
}

void painter::draw_borders(uint_ptr dc, const borders &borders, const position &place, bool)
{
	const HDC to = reinterpret_cast<HDC>(dc);
	const RECT outer = box_of(place);
	const border *const sides[] = {&borders.top, &borders.right, &borders.bottom, &borders.left};
	const auto shows = [](const border &one) { return one.width > 0 && one.style > border_style_hidden; };
	const auto thick = [&](const border &one) { return shows(one) ? std::max(1L, std::lround(one.width)) : 0L; };
	const RECT inner = {outer.left + thick(borders.left), outer.top + thick(borders.top), outer.right - thick(borders.right),
		outer.bottom - thick(borders.bottom)};
	if (is_empty(outer) || !borders.is_visible())
		return;
	if (is_round(borders.radius)) {
		auto inside = borders.radius;
		margins widths;
		widths.left = pixel_t(thick(borders.left));
		widths.right = pixel_t(thick(borders.right));
		widths.top = pixel_t(thick(borders.top));
		widths.bottom = pixel_t(thick(borders.bottom));
		inside -= widths;
		const HRGN ring = round_region(outer, borders.radius);
		if (!is_empty(inner)) {
			const HRGN hole = round_region(inner, inside);
			CombineRgn(ring, ring, hole, RGN_DIFF);
			DeleteObject(hole);
		}
		const int state = SaveDC(to);
		ExtSelectClipRgn(to, ring, RGN_AND);
		/* The strips reach the middle here, so that the curves are filled; the ring keeps them to the frame. */
		const LONG half = std::min(outer.right - outer.left, outer.bottom - outer.top) / 2;
		const RECT middle = {outer.left + half, outer.top + half, outer.right - half, outer.bottom - half};
		for (int side = 0; side < 4; ++side)
			if (shows(*sides[side]))
				draw_strip(to, outer, middle, side, sides[side]->color);
		RestoreDC(to, state);
		DeleteObject(ring);
		return;
	}
	for (int side = 0; side < 4; ++side) {
		const border &one = *sides[side];
		const bool far_side = side == 1 || side == 2, along = side == 0 || side == 2;
		if (!shows(one))
			continue;
		const auto between = [&](LONG part, LONG whole) {
			return RECT{outer.left + (inner.left - outer.left) * part / whole, outer.top + (inner.top - outer.top) * part / whole,
				outer.right - (outer.right - inner.right) * part / whole, outer.bottom - (outer.bottom - inner.bottom) * part / whole};
		};
		switch (one.style) {
		case border_style_dotted:
		case border_style_dashed: {
			const RECT strip = {side == 1 ? inner.right : outer.left, side == 2 ? inner.bottom : outer.top, side == 3 ? inner.left : outer.right,
				side == 0 ? inner.top : outer.bottom};
			draw_dashes(to, strip, along, one.style == border_style_dotted, one.color);
			break;
		}
		case border_style_double:
			draw_strip(to, outer, between(1, 3), side, one.color);
			draw_strip(to, between(2, 3), inner, side, one.color);
			break;
		case border_style_groove:
		case border_style_ridge: {
			const bool sunken = one.style == border_style_groove;
			draw_strip(to, outer, between(1, 2), side, shaded(one.color, far_side != sunken));
			draw_strip(to, between(1, 2), inner, side, shaded(one.color, far_side == sunken));
			break;
		}
		case border_style_inset:
		case border_style_outset:
			draw_strip(to, outer, inner, side, shaded(one.color, far_side == (one.style == border_style_outset)));
			break;
		default:
			draw_strip(to, outer, inner, side, one.color);
			break;
		}
	}
}

void painter::draw_list_marker(uint_ptr dc, const list_marker &marker)
{
	const HDC to = reinterpret_cast<HDC>(dc);
	const RECT box = box_of(marker.pos);
	if (!marker.image.empty()) {
		if (host.picture_draw)
			host.picture_draw(host.context, marker.image.c_str(), marker.baseurl ? marker.baseurl : "", to, &box);
		return;
	}
	if (marker.marker_type == list_style_type_square) {
		fill(to, box, marker.color);
	} else if (marker.marker_type == list_style_type_disc || marker.marker_type == list_style_type_circle) {
		const HPEN pen = CreatePen(PS_SOLID, 1, plain(marker.color));
		const HBRUSH brush = marker.marker_type == list_style_type_disc ? CreateSolidBrush(plain(marker.color)) : nullptr;
		const HGDIOBJ old_pen = SelectObject(to, pen), old_brush = SelectObject(to, brush ? HGDIOBJ(brush) : GetStockObject(NULL_BRUSH));
		Ellipse(to, box.left, box.top, box.right, box.bottom);
		SelectObject(to, old_brush);
		SelectObject(to, old_pen);
		if (brush)
			DeleteObject(brush);
		DeleteObject(pen);
	}
}

void painter::set_clip(const position &place, const border_radiuses &radius)
{
	const RECT box = box_of(place);
	const HRGN region = round_region(box, radius);
	SaveDC(target);
	ExtSelectClipRgn(target, region, RGN_AND);
	DeleteObject(region);
}

void painter::del_clip() { RestoreDC(target, -1); }

/* ---- pictures and style sheets ---- */

void painter::load_image(const char *, const char *, bool) {}

void painter::get_image_size(const char *address, const char *from, size &size)
{
	SIZE found = {};
	if (address && *address && host.picture_size && host.picture_size(host.context, address, from ? from : "", &found)) {
		size.width = pixel_t(found.cx);
		size.height = pixel_t(found.cy);
	} else {
		size.width = size.height = 0;
	}
}

void painter::set_base_url(const char *address) { base = address ? address : ""; }

void painter::import_css(string &text, const string &address, string &from)
{
	char *found = nullptr;
	char *const sheet = host.style_sheet ? host.style_sheet(host.context, address.c_str(), from.empty() ? base.c_str() : from.c_str(), &found) : nullptr;
	text = sheet ? sheet : "";
	if (found)
		from = found;
	if (sheet)
		HeapFree(GetProcessHeap(), 0, sheet);
	if (found)
		HeapFree(GetProcessHeap(), 0, found);
}

/* ---- what the library over this one does by itself ---- */

void painter::set_caption(const char *) {}
void painter::link(const std::shared_ptr<document> &, const element::ptr &) {}
void painter::on_anchor_click(const char *, const element::ptr &) {}
void painter::on_mouse_event(const element::ptr &, litehtml::mouse_event) {}
void painter::set_cursor(const char *) {}

/* ---- the window ---- */

void painter::get_viewport(position &viewport) const { viewport = position(0, 0, pixel_t(width), pixel_t(height)); }

void painter::get_media_features(media_features &media) const
{
	media.type = media_type_screen;
	media.width = pixel_t(width);
	media.height = pixel_t(height);
	media.device_width = pixel_t(GetSystemMetrics(SM_CXSCREEN));
	media.device_height = pixel_t(GetSystemMetrics(SM_CYSCREEN));
	media.color = 8;
	media.color_index = 256;
	media.monochrome = 0;
	media.resolution = 96;
}

void painter::get_language(string &language, string &culture) const
{
	WCHAR name[LOCALE_NAME_MAX_LENGTH] = L"en";
	GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH);
	const auto whole = narrow(name);
	const auto dash = whole.find('-');
	language = whole.substr(0, dash);
	culture = dash == std::string::npos ? "" : whole.substr(dash + 1);
}

/* The colours of the desktop, by the names style sheets have for them. */
string painter::resolve_color(const string &name) const
{
	static constexpr struct {
		const char *name;
		int index;
	} colors[] = {{"activeborder", COLOR_ACTIVEBORDER}, {"activecaption", COLOR_ACTIVECAPTION}, {"appworkspace", COLOR_APPWORKSPACE},
		{"background", COLOR_BACKGROUND}, {"buttonface", COLOR_BTNFACE}, {"buttonhighlight", COLOR_BTNHIGHLIGHT}, {"buttonshadow", COLOR_BTNSHADOW},
		{"buttontext", COLOR_BTNTEXT}, {"captiontext", COLOR_CAPTIONTEXT}, {"graytext", COLOR_GRAYTEXT}, {"highlight", COLOR_HIGHLIGHT},
		{"highlighttext", COLOR_HIGHLIGHTTEXT}, {"inactiveborder", COLOR_INACTIVEBORDER}, {"inactivecaption", COLOR_INACTIVECAPTION},
		{"inactivecaptiontext", COLOR_INACTIVECAPTIONTEXT}, {"infobackground", COLOR_INFOBK}, {"infotext", COLOR_INFOTEXT}, {"menu", COLOR_MENU},
		{"menutext", COLOR_MENUTEXT}, {"scrollbar", COLOR_SCROLLBAR}, {"threeddarkshadow", COLOR_3DDKSHADOW}, {"threedface", COLOR_3DFACE},
		{"threedhighlight", COLOR_3DHIGHLIGHT}, {"threedlightshadow", COLOR_3DLIGHT}, {"threedshadow", COLOR_3DSHADOW}, {"window", COLOR_WINDOW},
		{"windowframe", COLOR_WINDOWFRAME}, {"windowtext", COLOR_WINDOWTEXT}};
	for (const auto &one : colors)
		if (!t_strcasecmp(one.name, name.c_str())) {
			const COLORREF color = GetSysColor(one.index);
			char text[8];
			wsprintfA(text, "#%02x%02x%02x", GetRValue(color), GetGValue(color), GetBValue(color));
			return text;
		}
	return {};
}
