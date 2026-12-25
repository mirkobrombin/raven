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
