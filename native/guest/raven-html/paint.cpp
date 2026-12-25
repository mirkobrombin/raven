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
