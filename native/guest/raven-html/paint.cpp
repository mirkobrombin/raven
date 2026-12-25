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
