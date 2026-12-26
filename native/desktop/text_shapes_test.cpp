// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The forms Arabic letters take beside each other in a font that has them all, as Uniscribe chooses them with Arial, which draws a letter's
// form between two others with the glyph of the form that begins a word.

#include "text_shapes.h"

#include <iostream>

namespace {

struct Expected {
	char16_t shown;
	int justification;
	bool starts, mark, hidden;
};

struct Case {
	const char *name;
	std::u16string_view text;
	std::vector<Expected> glyphs;
};

const Case cases[] = {
	{"arabic", u"\u0645\u0631\u062d\u0628\u0627", {{0xfee3, 0, 1, 0, 0}, {0xfeae, 13, 1, 0, 0}, {0xfea3, 0, 1, 0, 0}, {0xfe92, 12, 1, 0, 0}, {0xfe8e, 9, 1, 0, 0}}},
	{"words", u"\u0628\u0628\u0628 \u0628", {{0xfe91, 0, 1, 0, 0}, {0xfe92, 12, 1, 0, 0}, {0xfe90, 9, 1, 0, 0}, {0x0020, 1, 1, 0, 0}, {0x0628, 0, 1, 0, 0}}},
	{"lam alef", u"\u0628\u0644\u0627\u0628", {{0xfe91, 0, 1, 0, 0}, {0xfefc, 7, 1, 0, 0}, {0x0628, 0, 1, 0, 0}}},
	{"marks", u"\u0628\u064e\u0628", {{0xfe91, 0, 1, 0, 0}, {0x064e, 0, 0, 1, 0}, {0xfe90, 9, 1, 0, 0}}},
	{"digits", u"\u0661\u0662", {{0x0661, 2, 1, 0, 0}, {0x0662, 2, 1, 0, 0}}},
	{"apart", u"\u0628\u200c\u0628", {{0x0628, 0, 1, 0, 0}, {0x0020, 0, 1, 0, 1}, {0x0628, 0, 1, 0, 0}}},
	{"stretched", u"\u0628\u0640\u0628", {{0xfe91, 0, 1, 0, 0}, {0x0640, 8, 1, 0, 0}, {0xfe90, 9, 1, 0, 0}}},
	{"persian", u"\u06a9\u06cc\u0686", {{0xfb90, 0, 1, 0, 0}, {0xfbff, 12, 1, 0, 0}, {0xfb7b, 7, 1, 0, 0}}},
};

}

int main()
{
	int failures = 0;
	const raven::TextItemSettings settings;
	for (const auto &one : cases) {
		const auto divided = raven::divide_text(one.text, &settings);
		const auto glyphs = raven::shape_text(one.text, divided.items.front(), true, [](char16_t) { return true; });
		bool same = glyphs.size() == one.glyphs.size();
		for (size_t i = 0; same && i < glyphs.size(); ++i) {
			const auto &made = glyphs[i];
			const auto &wanted = one.glyphs[i];
			same = made.justification == wanted.justification && made.starts == wanted.starts && made.mark == wanted.mark &&
				made.hidden == wanted.hidden && made.shown == std::u16string(1, wanted.shown);
			if (!same)
				std::cout << "glyph " << i << ": " << std::hex << unsigned(made.shown.empty() ? 0 : made.shown.front()) << std::dec << "/" << int(made.justification)
					<< made.starts << made.mark << made.hidden << "\n";
		}
		if (!same) {
			std::cout << "FAIL " << one.name << ": " << glyphs.size() << " glyphs\n";
			++failures;
		}
	}
	for (const uint16_t script : {uint16_t(0), uint16_t(3)}) {
		const auto glyphs = raven::shape_text(u"\u00ad", {.script = script}, true, [](char16_t) { return true; });
		if (glyphs.size() != 1 || glyphs[0].hidden != (script != 0)) {
			std::cout << "FAIL soft hyphen in script " << script << "\n";
			++failures;
		}
	}
	std::cout << std::size(cases) << " texts, " << failures << " failed\n";
	return failures ? 1 : 0;
}
