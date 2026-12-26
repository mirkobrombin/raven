#include "api.h"
#include "mapping.h"
#include "gdi.h"
#include "text_shapes.h"
#include "nt/kernel_context.h"
#include "nt/locales.h"
#include "nt/text.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <numeric>
#include <vector>
#include <string>
#include <optional>
#include <memory>
#include <map>
#include <set>
#include <span>
#include <utility>
#include <sys/mman.h>

#ifdef RAVEN_SKIA

namespace raven {

namespace {

// The tag of a script in the tables of fonts: 0 where Uniscribe has none.
uint32_t open_type_script(uint16_t script)
{
	const auto tag = [](const char (&name)[5]) { return uint32_t(name[0]) | uint32_t(name[1]) << 8 | uint32_t(name[2]) << 16 | uint32_t(name[3]) << 24; };
	switch (script) {
	case 0x05: case 0x06: case 0x58: return tag("latn");
	case 0x07: return tag("grek");
	case 0x08: return tag("cyrl");
	case 0x09: return tag("armn");
	case 0x0a: return tag("geor");
	case 0x0e: return tag("kana");
	case 0x11: case 0x16: return tag("hani");
	case 0x13: return tag("hang");
	case 0x14: return tag("bopo");
	case 0x15: return tag("yi  ");
	case 0x18: case 0x19: return tag("hebr");
	case 0x1a: case 0x1b: case 0x1c: case 0x1d: return tag("arab");
	case 0x1e: return tag("syrc");
	case 0x1f: case 0x20: case 0x21: return tag("thai");
	case 0x22: case 0x23: return tag("deva");
	case 0x24: case 0x25: return tag("taml");
	case 0x26: case 0x27: case 0x28: return tag("beng");
	case 0x29: case 0x2a: return tag("guru");
	case 0x2b: case 0x2c: case 0x2d: return tag("gujr");
	case 0x2e: case 0x2f: return tag("orya");
	case 0x30: case 0x31: return tag("telu");
	case 0x32: case 0x33: return tag("knda");
	case 0x34: case 0x35: return tag("mlym");
	case 0x36: case 0x37: return tag("tibt");
	case 0x38: case 0x39: return tag("lao ");
	case 0x3a: case 0x3b: return tag("khmr");
	case 0x3c: return tag("mymr");
	case 0x3e: case 0x3f: return tag("mong");
	case 0x40: return tag("ethi");
	case 0x42: return tag("thaa");
	case 0x43: return tag("cans");
	case 0x44: return tag("cher");
	case 0x45: return tag("brai");
	case 0x46: return tag("runr");
	case 0x47: return tag("ogam");
	case 0x48: return tag("sinh");
	case 0x4b: return tag("tale");
	case 0x4c: return tag("talu");
	case 0x4f: return tag("nko ");
	case 0x54: return tag("tfng");
	case 0x5e: return tag("bugi");
	case 0x60: return tag("copt");
	default: return 0;
	}
}

// The glyphs of the cluster of the characters from first to last, whose next cluster stands to its right or, reversed, to its left.
std::pair<int32_t, int32_t> cluster_glyphs(std::span<const uint16_t> clusters, size_t first, size_t last, int32_t glyphs, bool reversed)
{
	const int32_t own = std::min<int32_t>(clusters[first], glyphs), next = last < clusters.size() ? clusters[last] : reversed ? -1 : glyphs;
	if (reversed)
		return {std::clamp(next + 1, 0, own), std::min(own + 1, glyphs)};
	return {own, std::clamp(next, own, glyphs)};
}

// Where the characters of a run stand: the place each begins at and the last ends at, from the side the run starts from.
struct CharacterPlaces {
	std::vector<int32_t> places;
	std::vector<size_t> clusters;
};

std::vector<uint16_t> to_units(std::u16string_view text)
{
	return std::vector<uint16_t>(text.begin(), text.end());
}

void write_size(const ApiCall &call, uint64_t address, int32_t width, int32_t height)
{
	if (!address)
		return;
	call.store<int32_t>(address, width);
	call.store<int32_t>(address + 4, height);
}

std::u16string widen(const ApiCall &call, uint64_t address, int32_t count, bool ansi)
{
	if (count < 0)
		throw uint32_t(87);
	if (count > 65536)
		throw uint32_t(87);
	if (!count)
		return {};
	if (!ansi) {
		const auto bytes = call.read(address, size_t(count) * 2);
		std::u16string text(size_t(count), 0);
		std::memcpy(text.data(), bytes.data(), bytes.size());
		return text;
	}
	const auto bytes = call.read(address, size_t(count));
	return from_ansi(std::string(bytes.begin(), bytes.end()), system_ansi_page());
}

// An outline as TTPOLYGONHEADERs, each with its TTPOLYCURVEs: sizes and kinds, and points whose numbers are 16.16.
std::vector<uint8_t> glyph_polygons(const TextRenderer::GlyphOutline &outline)
{
	std::vector<uint8_t> bytes;
	const auto put = [&](uint32_t value, size_t size) {
		for (size_t index = 0; index < size; ++index)
			bytes.push_back(uint8_t(value >> (index * 8)));
	};
	const auto put_point = [&](const TextRenderer::GlyphOutline::Point &point) {
		put(uint32_t(int32_t(std::lround(point.x * 65536.0))), 4);
		put(uint32_t(int32_t(std::lround(point.y * 65536.0))), 4);
	};
	for (const auto &contour : outline.contours) {
		const size_t start = bytes.size();
		put(0, 4);
		put(24, 4);
		put_point(contour.start);
		for (const auto &part : contour.parts) {
			put(part.kind, 2);
			put(uint32_t(part.points.size()), 2);
			for (const auto &point : part.points)
				put_point(point);
		}
		const uint32_t size = uint32_t(bytes.size() - start);
		std::memcpy(bytes.data() + start, &size, 4);
	}
	return bytes;
}

// The usual Windows faces the bundled fonts stand for.
std::vector<InstalledFamily> usual_families()
{
	static const char16_t *const usual[] = {u"Arial", u"Courier New", u"Times New Roman", u"MS Shell Dlg", u"MS Sans Serif", u"Tahoma",
		u"Segoe UI", u"Verdana", u"Lucida Console", u"Consolas", u"Microsoft Sans Serif"};
	std::vector<InstalledFamily> families;
	for (const auto *name : usual) {
		InstalledFamily family{name};
		const std::u16string_view view(name);
		family.fixed = view == u"Courier New" || view == u"Lucida Console" || view == u"Consolas";
		family.unicode_ranges[0] = 3;
		family.code_pages[0] = 1;
		families.push_back(family);
	}
	return families;
}

// The family of a name, listed or not; nothing for one text falls back for.
std::optional<InstalledFamily> family_named(std::u16string_view name)
{
	for (auto &family : usual_families())
		if (equal_fold(family.name, name))
			return std::move(family);
	return find_font_family(name);
}

// The families GDI enumerates: the usual ones, then every family installed in the prefix. Those of one name are its faces, bold and
// slanted ones too.
std::vector<InstalledFamily> enumerable_families(std::u16string_view wanted)
{
	auto families = usual_families();
	if (!wanted.empty()) {
		std::erase_if(families, [&](const InstalledFamily &family) { return !equal_fold(family.name, wanted); });
		return families.empty() ? installed_font_faces(wanted) : families;
	}
	for (auto &installed : installed_font_families())
		if (std::none_of(families.begin(), families.end(), [&](const InstalledFamily &family) { return equal_fold(family.name, installed.name); }))
			families.push_back(std::move(installed));
	return families;
}

// In the order of the code page bits of a font signature; the last bit is the symbol set.
constexpr struct CharacterSet { uint32_t charset, code_page; int bit; } character_sets[] = {
	{0, 1252, 0}, {238, 1250, 1}, {204, 1251, 2}, {161, 1253, 3}, {162, 1254, 4}, {177, 1255, 5}, {178, 1256, 6}, {186, 1257, 7},
	{163, 1258, 8}, {222, 874, 16}, {128, 932, 17}, {134, 936, 18}, {129, 949, 19}, {136, 950, 20}, {130, 1361, 21}, {2, 42, 31},
};

// The LOGFONT of an enumerated family and the NEWTEXTMETRICEX that follows the ENUMLOGFONTEX at metrics: the ANSI forms keep characters
// in bytes, so their fields after tmLastChar sit four bytes earlier. Sizes are those of a 12-pixel em, and italic is 255, as on Windows.
void describe_family(std::vector<uint8_t> &record, size_t metrics, const InstalledFamily &family, bool ansi, uint8_t charset)
{
	const auto put = [&](size_t at, int32_t value) { std::memcpy(record.data() + at, &value, 4); };
	const int32_t weight = int32_t(family.weight);
	// The LOGFONT of a TrueType face as the enumeration gives it: the cell height and average width of the metrics below, stroke
	// output and clip precision and proof quality.
	put(0, 16);
	put(4, 7);
	put(16, weight);
	record[20] = family.italic ? 0xff : 0;
	record[23] = charset;
	record[24] = 3;
	record[25] = 2;
	record[26] = 1;
	record[27] = family.fixed ? 0x31 : 0x22;
	put(metrics, 16);
	put(metrics + 4, 13);
	put(metrics + 8, 3);
	put(metrics + 12, 4);
	put(metrics + 20, 7);
	put(metrics + 24, family.fixed ? 7 : 16);
	put(metrics + 28, weight);
	put(metrics + 36, 96);
	put(metrics + 40, 96);
	size_t at = metrics + 44;
	if (ansi) {
		record[at] = 0x20;
		record[at + 1] = 0xff;
		record[at + 2] = 0x1f;
		record[at + 3] = 0x20;
		at += 4;
	} else {
		const uint16_t characters[] = {0x20, 0xfffc, 0x1f, 0x20};
		std::memcpy(record.data() + at, characters, sizeof characters);
		at += 8;
	}
	record[at] = family.italic ? 0xff : 0;
	// TMPF_TRUETYPE | TMPF_VECTOR, and the bit Windows sets for a variable pitch, under the family kind.
	record[at + 3] = uint8_t((family.fixed ? 0x06 : 0x07) | (family.fixed ? 0x30 : 0x20));
	record[at + 4] = charset;
	at += 8;
	put(at, (family.weight >= 600 ? 0x20 : 0) | (family.italic ? 0x01 : 0) | (family.weight < 600 && !family.italic ? 0x40 : 0));
	put(at + 4, 2048);
	put(at + 8, 2355);
	put(at + 12, 900);
	for (size_t i = 0; i < 4; ++i)
		put(at + 16 + i * 4, int32_t(family.unicode_ranges[i]));
	put(at + 32, int32_t(family.code_pages[0]));
	put(at + 36, int32_t(family.code_pages[1]));
}

std::u16string_view style_of(const InstalledFamily &family)
{
	if (family.weight >= 600)
		return family.italic ? u"Bold Italic" : u"Bold";
	return family.italic ? u"Italic" : u"Regular";
}

// The character sets a face covers, from the code page bits of its OS/2 table in the order TranslateCharsetInfo gives them, each with
// the script name EnumFontFamiliesEx reports. A symbol font has the symbol set alone; a face that claims none is Western.
struct FontScript {
	uint8_t charset;
	const char16_t *script;
};

std::vector<FontScript> scripts_of(const InstalledFamily &family)
{
	static const struct { int bit; FontScript script; } bits[] = {
		{0, {0, u"Western"}}, {1, {238, u"Central European"}}, {2, {204, u"Cyrillic"}}, {3, {161, u"Greek"}}, {4, {162, u"Turkish"}},
		{5, {177, u"Hebrew"}}, {6, {178, u"Arabic"}}, {7, {186, u"Baltic"}}, {8, {163, u"Vietnamese"}}, {16, {222, u"Thai"}},
		{17, {128, u"Japanese"}}, {18, {134, u"CHINESE_GB2312"}}, {19, {129, u"Hangul"}}, {20, {136, u"CHINESE_BIG5"}},
		{21, {130, u"Hangul(Johab)"}}};
	if (family.code_pages[0] & 0x80000000U)
		return {{2, u"Symbol"}};
	std::vector<FontScript> scripts;
	for (const auto &entry : bits)
		if (family.code_pages[0] & (1U << entry.bit))
			scripts.push_back(entry.script);
	if (scripts.empty())
		scripts.push_back({0, u"Western"});
	return scripts;
}

// The reserved last argument of EnumFontFamiliesEx, which callers pass as zero, carries this when EnumFontFamilies forwards to it.
constexpr uint64_t once_marker = 0x52564e31;

// The records EnumFontFamiliesEx hands out for a family: one per character set it covers when DEFAULT_CHARSET (or no LOGFONT) asks
// for any, the one for the set asked for otherwise, and the first alone for the older EnumFontFamilies, which lists a family once.
std::vector<FontScript> enumerated_scripts(const InstalledFamily &family, int charset, bool once)
{
	auto scripts = scripts_of(family);
	if (once)
		scripts.resize(1);
	else if (charset != 1)
		std::erase_if(scripts, [&](const FontScript &script) { return script.charset != charset; });
	return scripts;
}

}

void NativeDesktop::register_text_api(ApiRegistry &registry)
{
	const auto require_dc = [this](const ApiCall &call, size_t index) -> DesktopDC & {
		auto *dc = objects.dc(call[index]);
		if (!dc)
			throw uint32_t(6);
		return *dc;
	};
	const auto selected_font = [this](const DesktopDC &dc) -> const DesktopFont & {
		const auto *font = context_font(objects, dc);
		if (!font)
			throw uint32_t(6);
		return *font;
	};
	const auto guarded = [](ApiCall &call, uint64_t failure, const std::function<void()> &body) {
		try {
			body();
		} catch (const uint32_t &error) {
			call.fail(error, failure);
		} catch (const std::bad_alloc &) {
			call.fail(8, failure);
		}
	};
	// Cumulative advances: the qualified measurement when the font is inside the measured subset, the general one otherwise.
	const auto plain_advances = [this](std::span<const uint8_t, 92> definition, std::span<const uint16_t> units) {
		try {
			return objects.text().advances(definition, units);
		} catch (const uint32_t &error) {
			if (std::getenv("RAVEN_TRACE_API")) fprintf(stderr, "logical fallback after %u\n", error);
			return objects.text().logical_advances(definition, units);
		}
	};
	const auto has_character = [this](std::span<const uint8_t, 92> definition) -> HasCharacter {
		return [this, definition](char16_t character) {
			const uint16_t unit = character;
			return objects.text().logical_glyph_ids(definition, std::span<const uint16_t>(&unit, 1)).front() != 0;
		};
	};
	const auto shown_width = [plain_advances](std::span<const uint8_t, 92> definition, const ShapedGlyph &glyph) {
		return glyph.mark || glyph.hidden ? 0 : plain_advances(definition, to_units(glyph.shown)).back();
	};
	// The same, for a text whose letters join: the characters of a glyph share its width.
	const auto measured_advances = [=](std::span<const uint8_t, 92> definition, std::span<const uint16_t> units) {
		const std::u16string text(units.begin(), units.end());
		if (!needs_visual_order(text))
			return plain_advances(definition, units);
		std::vector<int32_t> widths(units.size());
		for (const auto &glyph : visual_text(text, {}, has_character(definition)).glyphs) {
			const auto width = shown_width(definition, glyph);
			for (size_t i = 0; i < glyph.count; ++i)
				widths[glyph.first + i] = width / int32_t(glyph.count) + (i + 1 == glyph.count ? width % int32_t(glyph.count) : 0);
		}
		for (size_t i = 1; i < widths.size(); ++i)
			widths[i] += widths[i - 1];
		return widths;
	};
	// How a line with text from the right is drawn: the characters to show from the left, and where each stands. Every character of the
	// line brings the width it has there.
	struct PlacedLine {
		std::vector<uint16_t> units;
		std::vector<int32_t> offsets;
		int32_t width = 0;
	};
	const auto placed_line = [this, has_character](std::span<const uint8_t, 92> definition, std::u16string_view text, bool from_right, std::span<const int32_t> widths) {
		PlacedLine line;
		TextItemSettings settings;
		settings.level = from_right;
		const auto seen = visual_text(text, settings, has_character(definition));
		// A mark goes over the middle of its letter, which comes after it where the text runs from the right.
		int32_t base_left = 0, base_width = 0;
		std::vector<size_t> waiting;
		const auto put_mark = [&](size_t at) {
			const auto glyph = objects.text().logical_glyph_ids(definition, std::span<const uint16_t>(&line.units[at], 1)).front();
			if (!glyph)
				return;
			const auto box = objects.text().logical_glyph_box(definition, glyph);
			line.offsets[at] = base_left + (base_width - box.left - box.right) / 2;
		};
		for (const auto &glyph : seen.glyphs) {
			const bool right = seen.levels[glyph.first] & 1;
			if (glyph.starts) {
				base_left = line.width;
				base_width = 0;
				for (size_t i = 0; i < glyph.count; ++i)
					base_width += widths[glyph.first + i];
				line.width += base_width;
			}
			for (const auto unit : glyph.shown) {
				line.units.push_back(unit);
				line.offsets.push_back(glyph.mark ? line.width : base_left);
			}
			if (glyph.mark && right)
				waiting.push_back(line.units.size() - 1);
			else if (glyph.mark)
				put_mark(line.units.size() - 1);
			else if (glyph.starts)
				for (const auto at : std::exchange(waiting, {}))
					put_mark(at);
		}
		return line;
	};
	// How far each character moves the next one with the spacing of the context, in the units its font is in; none without any spacing.
	const auto spaced_deltas = [this, measured_advances](const DesktopDC &dc, std::span<const uint8_t, 92> definition, std::span<const uint16_t> units,
		bool glyphs) -> std::vector<int32_t> {
		const auto &spacing = dc.spacing;
		if (units.empty() || (!spacing.character && !spacing.breaks))
			return {};
		auto widths = glyphs ? objects.text().logical_glyph_advances(definition, units) : measured_advances(definition, units);
		for (size_t i = widths.size(); !glyphs && i-- > 1;)
			widths[i] -= widths[i - 1];
		const double scale = dc.mapped ? DeviceMap(dc).scale_x : 1;
		const auto scaled = [scale](int64_t value) { return int32_t(std::lround(double(value) * scale)); };
		int64_t spaces = 0;
		for (size_t i = 0; i < widths.size(); ++i) {
			widths[i] += scaled(spacing.character);
			if (glyphs || !spacing.breaks || units[i] != ' ')
				continue;
			// The width goes to the spaces in even parts, whose rounding never adds up.
			const auto until = [&](int64_t space) { return scaled(int64_t(spacing.breaks_width) * space / spacing.breaks); };
			widths[i] += until(spaces + 1) - until(spaces);
			++spaces;
		}
		return widths;
	};
	const auto spaced_advances = [measured_advances, spaced_deltas](const DesktopDC &dc, std::span<const uint8_t, 92> definition, std::span<const uint16_t> units) {
		auto advances = spaced_deltas(dc, definition, units, false);
		if (advances.empty())
			return measured_advances(definition, units);
		for (size_t i = 1; i < advances.size(); ++i)
			advances[i] += advances[i - 1];
		return advances;
	};
	// Draws one run of text with GDI alignment, background and clipping rules; returns the run's advance width. With glyphs set the run
	// holds glyph identifiers of the selected font (ETO_GLYPH_INDEX, Uniscribe) instead of characters.
	const auto draw_run = [this, measured_advances, spaced_deltas, placed_line](DesktopDC &dc, int32_t x, int32_t y, uint32_t options, const DesktopRect *clip_rect,
		std::u16string_view text, std::span<const int32_t> deltas, bool glyphs = false, bool shown_as_is = false, std::span<const int32_t> shifts = {}) -> int32_t {
		Painter painter(objects, dc);
		const auto &font = *context_font(objects, dc);
		const auto metrics = objects.text().logical_metrics(font.definition);
		auto units = to_units(text);
		// lfEscapement turns the run about its reference point, in tenths of a degree counterclockwise.
		int32_t escapement = 0;
		std::memcpy(&escapement, font.definition.data() + 8, 4);
		escapement %= 3600;
		const int64_t pivot_x = int64_t(x) + dc.origin_x, pivot_y = int64_t(y) + dc.origin_y;
		int32_t advance = 0;
		std::vector<int32_t> offsets, spaced;
		if (deltas.empty()) {
			spaced = spaced_deltas(dc, font.definition, units, glyphs);
			deltas = spaced;
		}
		// The reading order of the run or of the context: ETO_RTLREADING and TA_RTLREADING.
		const bool from_right = ((options & 0x80) || (dc.text_align & 0x100)) && !shown_as_is;
		if (!glyphs && !units.empty() && (from_right || (!shown_as_is && needs_visual_order(text)))) {
			std::vector<int32_t> widths(deltas.begin(), deltas.end());
			if (widths.empty()) {
				widths = measured_advances(font.definition, units);
				for (size_t i = widths.size(); i-- > 1;)
					widths[i] -= widths[i - 1];
			}
			auto line = placed_line(font.definition, text, from_right, widths);
			units = std::move(line.units);
			offsets = std::move(line.offsets);
			advance = line.width;
		} else if (!units.empty()) {
			if (!deltas.empty()) {
				int32_t position = 0;
				for (size_t i = 0; i < units.size(); ++i) {
					offsets.push_back(position);
					position += deltas[i];
				}
				advance = position;
			} else if (glyphs) {
				for (const auto width : objects.text().logical_glyph_advances(font.definition, units))
					advance += width;
			} else {
				const auto cumulative = measured_advances(font.definition, units);
				advance = cumulative.back();
			}
		}
		for (size_t i = 0; i < shifts.size() && i < offsets.size(); ++i)
			offsets[i] += shifts[i];
		// Horizontal alignment moves the starting point by the run width; vertical alignment by the cell.
		const uint32_t align = dc.text_align;
		if ((align & 6) == 6)
			x -= advance / 2;
		else if (align & 2)
			x -= advance;
		if ((align & 24) == 24)
			y -= metrics.ascent;
		else if (align & 8)
			y -= metrics.height;
		const int64_t device_x = int64_t(x) + dc.origin_x, device_y = int64_t(y) + dc.origin_y;
		DesktopRect clip{INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX};
		if (clip_rect && (options & 4))
			clip = *clip_rect;
		if (clip_rect && (options & 2)) {
			DesktopBrush brush;
			brush.color = dc.background_color;
			painter.fill(clip_rect->left, clip_rect->top, clip_rect->right, clip_rect->bottom, brush);
		}
		if (!units.empty() && dc.background_mode == 2 && !escapement) {
			DesktopBrush brush;
			brush.color = dc.background_color;
			const int32_t left = std::min(x, x + advance), right = std::max(x, x + advance);
			painter.fill(std::max(left, clip.left), std::max(y, clip.top), std::min(right, clip.right), std::min(y + metrics.height, clip.bottom), brush);
		}
		if (units.empty())
			return advance;
		// What a run says of its advances may be less than its ink takes, or nothing at all, as for a glyph drawn by itself.
		int32_t reach = std::max(advance, 0);
		for (const auto offset : offsets)
			reach = std::max(reach, offset);
		const int32_t margin = 4;
		const uint32_t box_width = uint32_t(std::min<int64_t>(int64_t(reach) + 2 * margin + 2 * metrics.height, 16384));
		const uint32_t box_height = uint32_t(metrics.height + 4);
		std::vector<uint8_t> coverage;
		try {
			// Qualified fonts keep their measured monochrome glyphs; everything else is anti-aliased.
			if (glyphs)
				coverage = objects.text().render_glyphs(font.definition, units, box_width, box_height, margin, 2, offsets);
			else try {
				std::vector<std::array<int32_t, 2>> positions;
				for (const auto offset : offsets)
					positions.push_back({offset, 0});
				const auto binary = objects.text().mask(font.definition, units, box_width, box_height, margin, 2, positions);
				coverage.assign(binary.size(), 0);
				for (size_t i = 0; i < binary.size(); ++i)
					coverage[i] = binary[i] ? 255 : 0;
			} catch (const uint32_t &) {
				coverage = objects.text().render(font.definition, units, box_width, box_height, margin, 2, offsets);
			}
		} catch (const uint32_t &) {
			return advance;
		}
		const bool underline = font.definition[21] != 0, strike = font.definition[22] != 0;
		const uint32_t color = dc.text_color;
		const auto blend = [&](int64_t px, int64_t py, uint32_t ink, uint8_t alpha) {
			if (alpha >= 250 || painter.bitmap.depth == 1) {
				painter.plot(px, py, ink, 13);
				return;
			}
			if (!painter.visible(px, py))
				return;
			const uint32_t below = painter.read(px, py);
			const auto mix = [&](uint32_t foreground, uint32_t background) { return (foreground * alpha + background * (255 - alpha) + 127) / 255; };
			painter.plot(px, py, mix(color_red(ink), color_red(below)) | mix(color_green(ink), color_green(below)) << 8 | mix(color_blue(ink), color_blue(below)) << 16, 13);
		};
		if (escapement) {
			// The lines go into the coverage first, so they turn with the glyphs.
			const int32_t thickness = std::max(1, int32_t(std::lround(metrics.height / 16.0)));
			const auto rule = [&](int32_t line_y) {
				for (int32_t t = 0; t < thickness; ++t)
					for (int32_t dx = 0; dx < advance; ++dx) {
						const int64_t row = 2 + line_y + t, column = margin + dx;
						if (row >= 0 && row < box_height && column >= 0 && column < box_width)
							coverage[size_t(row) * box_width + size_t(column)] = 255;
					}
			};
			if (underline)
				rule(metrics.ascent + std::max(1, metrics.descent / 3));
			if (strike)
				rule(metrics.ascent * 3 / 5);
			// Each device pixel of the turned box reads the coverage at the point it came from, between its four neighbours.
			const double angle = escapement * 3.14159265358979323846 / 1800.0, cosine = std::cos(angle), sine = std::sin(angle);
			const double box_x = double(device_x - margin - pivot_x), box_y = double(device_y - 2 - pivot_y);
			const auto turned = [&](double u, double v) { return std::array<double, 2>{u * cosine + v * sine, v * cosine - u * sine}; };
			double low_x = 0, low_y = 0, high_x = 0, high_y = 0;
			for (const auto &corner : {turned(box_x, box_y), turned(box_x + box_width, box_y), turned(box_x, box_y + box_height),
					turned(box_x + box_width, box_y + box_height)}) {
				low_x = std::min(low_x, corner[0]), high_x = std::max(high_x, corner[0]);
				low_y = std::min(low_y, corner[1]), high_y = std::max(high_y, corner[1]);
			}
			const auto sample = [&](double column, double row) -> uint32_t {
				const auto left = int64_t(std::floor(column)), top = int64_t(std::floor(row));
				const double across = column - double(left), down = row - double(top);
				const auto at = [&](int64_t c, int64_t r) -> double {
					return c >= 0 && r >= 0 && c < box_width && r < box_height ? coverage[size_t(r) * box_width + size_t(c)] : 0;
				};
				const double value = at(left, top) * (1 - across) * (1 - down) + at(left + 1, top) * across * (1 - down) +
					at(left, top + 1) * (1 - across) * down + at(left + 1, top + 1) * across * down;
				return uint32_t(std::lround(value));
			};
			for (auto py = int64_t(std::floor(low_y)); py <= int64_t(std::ceil(high_y)); ++py)
				for (auto px = int64_t(std::floor(low_x)); px <= int64_t(std::ceil(high_x)); ++px) {
					const double dx = double(px) + 0.5, dy = double(py) + 0.5;
					const double u = dx * cosine - dy * sine - box_x - 0.5, v = dx * sine + dy * cosine - box_y - 0.5;
					if (u < -1 || v < -1 || u > box_width || v > box_height)
						continue;
					const int64_t device_px = pivot_x + px, device_py = pivot_y + py;
					const int64_t logical_x = device_px - dc.origin_x, logical_y = device_py - dc.origin_y;
					if (logical_x < clip.left || logical_x >= clip.right || logical_y < clip.top || logical_y >= clip.bottom)
						continue;
					if (dc.background_mode == 2 && u >= margin && u < margin + advance && v >= 2 && v < 2 + metrics.height)
						painter.plot(device_px, device_py, dc.background_color, 13);
					if (const auto alpha = sample(u, v))
						blend(device_px, device_py, color, uint8_t(std::min<uint32_t>(alpha, 255)));
				}
			if (painter.changed() && dc.window && dc.leased && updated)
				drew(dc);
			return advance;
		}
		for (uint32_t row = 0; row < box_height; ++row)
			for (uint32_t column = 0; column < box_width; ++column) {
				const int64_t px = device_x - margin + column, py = device_y - 2 + row;
				const int64_t logical_x = px - dc.origin_x, logical_y = py - dc.origin_y;
				if (logical_x < clip.left || logical_x >= clip.right || logical_y < clip.top || logical_y >= clip.bottom)
					continue;
				if (const uint8_t alpha = coverage[size_t(row) * box_width + column])
					blend(px, py, color, alpha);
			}
		const int32_t thickness = std::max(1, int32_t(std::lround(metrics.height / 16.0)));
		const auto line_across = [&](int32_t line_y) {
			for (int32_t t = 0; t < thickness; ++t)
				for (int32_t dx = 0; dx < advance; ++dx) {
					const int64_t px = device_x + dx, py = device_y + line_y + t;
					const int64_t logical_x = px - dc.origin_x, logical_y = py - dc.origin_y;
					if (logical_x < clip.left || logical_x >= clip.right || logical_y < clip.top || logical_y >= clip.bottom)
						continue;
					painter.plot(px, py, color, 13);
				}
		};
		if (underline)
			line_across(metrics.ascent + std::max(1, metrics.descent / 3));
		if (strike)
			line_across(metrics.ascent * 3 / 5);
		if (painter.changed() && dc.window && dc.leased && updated)
			drew(dc);
		return advance;
	};
	const auto extended_text_out = [=, this](ApiCall &call, bool ansi) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			selected_font(dc);
			const uint32_t options = call.u32(3);
			const int32_t count = call.i32(6);
			std::optional<DesktopRect> rect;
			if (call[4] && (options & 6))
				rect = DesktopRect{call.load<int32_t>(call[4]), call.load<int32_t>(call[4] + 4), call.load<int32_t>(call[4] + 8), call.load<int32_t>(call[4] + 12)};
			// A rectangle given with its edges the wrong way round is taken in order, as MFC's FillSolidRect with a negative extent draws.
			if (rect && rect->left > rect->right)
				std::swap(rect->left, rect->right);
			if (rect && rect->top > rect->bottom)
				std::swap(rect->top, rect->bottom);
			if ((options & 2) && !rect)
				throw uint32_t(87);
			if (count < 0)
				throw uint32_t(87);
			// ETO_GLYPH_INDEX: the string is glyph identifiers, sixteen bits each in either form.
			const bool glyph_index = (options & 0x10) != 0;
			std::u16string text;
			if (count > 0 && glyph_index) {
				text.resize(size_t(count));
				const auto bytes = call.read(call[5], size_t(count) * 2);
				std::memcpy(text.data(), bytes.data(), bytes.size());
			} else if (count > 0) {
				text = widen(call, call[5], count, ansi);
			}
			std::vector<int32_t> deltas;
			if (call[7] && count > 0) {
				const bool pair = (options & 0x2000) != 0;
				const auto bytes = call.read(call[7], size_t(count) * (pair ? 8 : 4));
				for (int32_t i = 0; i < count; ++i) {
					int32_t value;
					std::memcpy(&value, bytes.data() + size_t(i) * (pair ? 8 : 4), 4);
					deltas.push_back(value);
				}
			}
			int32_t x = call.i32(1), y = call.i32(2);
			if (dc.text_align & 1) {
				x = dc.position_x;
				y = dc.position_y;
			}
			const auto advance = draw_run(dc, x, y, options, rect ? &*rect : nullptr, text, deltas, glyph_index);
			if (dc.text_align & 1)
				dc.position_x = x + advance;
			call.ret(1);
		});
	};
	registry.add("ExtTextOutW", 8, [=](ApiCall &call) { extended_text_out(call, false); });
	registry.add("ExtTextOutA", 8, [=](ApiCall &call) { extended_text_out(call, true); });
	const auto text_out = [=, this](ApiCall &call, bool ansi) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			selected_font(dc);
			if (call.i32(4) < 0)
				throw uint32_t(87);
			const auto text = call.i32(4) > 0 ? widen(call, call[3], call.i32(4), ansi) : std::u16string();
			int32_t x = call.i32(1), y = call.i32(2);
			if (dc.text_align & 1) {
				x = dc.position_x;
				y = dc.position_y;
			}
			const auto advance = draw_run(dc, x, y, 0, nullptr, text, {});
			if (dc.text_align & 1)
				dc.position_x = x + advance;
			call.ret(1);
		});
	};
	registry.add("TextOutW", 5, [=](ApiCall &call) { text_out(call, false); });
	registry.add("TextOutA", 5, [=](ApiCall &call) { text_out(call, true); });

	// ---- measurements ----
	const auto extent = [=, this](ApiCall &call, bool ansi) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto &font = selected_font(dc);
			const auto text = widen(call, call[1], call.i32(2), ansi);
			if (text.empty()) {
				write_size(call, call[3], 0, 0);
				call.ret(1);
				return;
			}
			const auto cumulative = spaced_advances(dc, font.definition, to_units(text));
			write_size(call, call[3], cumulative.back(), objects.text().logical_metrics(font.definition).height);
			call.ret(1);
		});
	};
	for (const auto *name : {"GetTextExtentPoint32W", "GetTextExtentPointW"})
		registry.add(name, 4, [=](ApiCall &call) { extent(call, false); });
	for (const auto *name : {"GetTextExtentPoint32A", "GetTextExtentPointA"})
		registry.add(name, 4, [=](ApiCall &call) { extent(call, true); });
	const auto extent_ex = [=, this](ApiCall &call, bool ansi) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto &font = selected_font(dc);
			const auto text = widen(call, call[1], call.i32(2), ansi);
			const int32_t max_extent = call.i32(3);
			std::vector<int32_t> cumulative;
			if (!text.empty())
				cumulative = spaced_advances(dc, font.definition, to_units(text));
			int32_t fit = 0;
			if (call[4]) {
				fit = int32_t(cumulative.size());
				if (max_extent >= 0)
					for (size_t i = 0; i < cumulative.size(); ++i)
						if (cumulative[i] > max_extent) {
							fit = int32_t(i);
							break;
						}
				call.store<int32_t>(call[4], fit);
			}
			if (call[5])
				for (size_t i = 0; i < cumulative.size(); ++i)
					call.store<int32_t>(call[5] + i * 4, cumulative[i]);
			write_size(call, call[6], cumulative.empty() ? 0 : cumulative.back(), cumulative.empty() ? 0 : objects.text().logical_metrics(font.definition).height);
			call.ret(1);
		});
	};
	registry.add("GetTextExtentExPointW", 7, [=](ApiCall &call) { extent_ex(call, false); });
	registry.add("GetTextExtentExPointA", 7, [=](ApiCall &call) { extent_ex(call, true); });
	const auto text_metrics = [=, this](ApiCall &call, bool ansi) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto &font = selected_font(dc);
			const auto info = objects.text().logical_metrics(font.definition);
			std::vector<uint8_t> bytes(ansi ? 56 : 60, 0);
			const auto put32 = [&](size_t at, int32_t value) { std::memcpy(bytes.data() + at, &value, 4); };
			put32(0, info.height); put32(4, info.ascent); put32(8, info.descent); put32(12, info.internal_leading);
			put32(16, info.external_leading); put32(20, info.average_width); put32(24, info.maximum_width);
			uint32_t weight;
			std::memcpy(&weight, font.definition.data() + 16, 4);
			put32(28, int32_t(weight ? weight : 400));
			put32(36, 96); put32(40, 96);
			size_t at = 44;
			if (ansi) {
				bytes[at] = uint8_t(info.first); bytes[at + 1] = uint8_t(std::min<uint32_t>(info.last, 255)); bytes[at + 2] = uint8_t(info.default_character); bytes[at + 3] = uint8_t(info.break_character);
				at += 4;
			} else {
				const uint16_t chars[4] = {info.first, info.last, info.default_character, info.break_character};
				std::memcpy(bytes.data() + at, chars, 8);
				at += 8;
			}
			bytes[at] = font.definition[20];
			bytes[at + 1] = font.definition[21];
			bytes[at + 2] = font.definition[22];
			bytes[at + 3] = info.pitch;
			bytes[at + 4] = font.definition[23] == 1 ? 0 : font.definition[23];
			call.write(call[1], bytes);
			call.ret(1);
		});
	};
	registry.add("GetTextMetricsW", 2, [=](ApiCall &call) { text_metrics(call, false); });
	// GetTextFaceW(dc, count, buffer): the face name of the font selected into the device context, cut to the buffer; without a buffer
	// the length it needs. Both count the terminating null.
	registry.add("GetTextFaceW", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto &font = selected_font(dc);
			std::u16string face;
			for (size_t at = 28; at + 1 < font.definition.size() && at < 28 + 64; at += 2) {
				const char16_t character = char16_t(font.definition[at] | font.definition[at + 1] << 8);
				if (!character)
					break;
				face.push_back(character);
			}
			// The face actually used, as Windows names it: the dialog aliases become the fonts the substitution table gives them, a face
			// the system enumerates keeps its own name, and any other comes out as the default face.
			if (equal_fold(face, u"ms shell dlg"))
				face = u"Microsoft Sans Serif";
			else if (equal_fold(face, u"ms shell dlg 2"))
				face = u"Tahoma";
			else {
				const auto family = family_named(face);
				face = family ? family->name : u"Arial";
			}
			if (!call[2]) {
				call.ret(face.size() + 1);
				return;
			}
			const int32_t count = call.i32(1);
			if (count <= 0) {
				call.fail(87);
				return;
			}
			face.resize(std::min(face.size(), size_t(count - 1)));
			call.put_wide(call[2], face, face.size() + 1);
			call.ret(face.size() + 1);
		});
	});
	// GetTextCharsetInfo(dc, FONTSIGNATURE, flags): the character set of the selected font, and the scripts and code pages its OS/2 table
	// claims; a face the system does not enumerate stands in for the default face, which covers Latin.
	// GetFontUnicodeRanges(dc, GLYPHSET): the runs of characters the font has glyphs for.
	registry.add("GetFontUnicodeRanges", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			std::vector<uint8_t> set(16, 0);
			uint32_t ranges = 0;
			const auto characters = objects.text().logical_characters(selected_font(require_dc(call, 0)).definition);
			const uint32_t glyphs = uint32_t(characters.size());
			for (size_t first = 0, next; first < characters.size(); first = next) {
				for (next = first + 1; next < characters.size() && characters[next].first == characters[next - 1].first + 1; ++next) {}
				for (const uint16_t value : {characters[first].first, uint16_t(next - first)}) {
					set.push_back(uint8_t(value));
					set.push_back(uint8_t(value >> 8));
				}
				++ranges;
			}
			const uint32_t size = uint32_t(set.size());
			std::memcpy(set.data(), &size, 4);
			std::memcpy(set.data() + 8, &glyphs, 4);
			std::memcpy(set.data() + 12, &ranges, 4);
			if (call[1])
				call.write(call[1], set);
			call.ret(size);
		});
	});
	registry.add("TranslateCharsetInfo", 3, [](ApiCall &call) {

		const uint32_t kind = call.u32(2);
		const uint32_t mask = kind == 3 && call[0] ? call.load<uint32_t>(call[0]) : 0;
		const auto found = std::find_if(std::begin(character_sets), std::end(character_sets), [&](const auto &set) {
			if (kind == 1) return set.charset == uint32_t(call[0]);
			if (kind == 2) return set.code_page == uint32_t(call[0]);
			return (mask >> set.bit & 1) != 0;
		});
		if (found == std::end(character_sets) || !call[1]) {
			call.ret(0);
			return;
		}
		std::vector<uint8_t> info(32, 0);
		std::memcpy(info.data(), &found->charset, 4);
		std::memcpy(info.data() + 4, &found->code_page, 4);
		const uint32_t bit = 1U << found->bit;
		std::memcpy(info.data() + 24, &bit, 4);
		call.write(call[1], info);
		call.ret(1);
	});
	// LOGFONT holds the character set past its numbers and three flag bytes; asking for the default answers ANSI.
	registry.add("GetTextCharset", 1, [=, this](ApiCall &call) {
		guarded(call, 1, [&] {
			const uint8_t charset = selected_font(require_dc(call, 0)).definition[23];
			call.ret(charset == 1 ? 0 : charset);
		});
	});
	registry.add("GetTextCharsetInfo", 3, [=, this](ApiCall &call) {
		guarded(call, 1, [&] {
			auto &dc = require_dc(call, 0);
			const auto &font = selected_font(dc);
			std::u16string face;
			for (size_t at = 28; at + 1 < font.definition.size() && at < 28 + 64; at += 2) {
				const char16_t character = char16_t(font.definition[at] | font.definition[at + 1] << 8);
				if (!character)
					break;
				face.push_back(character);
			}
			InstalledFamily family{face};
			family.unicode_ranges[0] = 3;
			family.code_pages[0] = 1;
			if (auto found = family_named(face))
				family = std::move(*found);
			if (call[1]) {
				std::vector<uint8_t> signature(24, 0);
				std::memcpy(signature.data(), family.unicode_ranges, 16);
				std::memcpy(signature.data() + 16, family.code_pages, 8);
				call.write(call[1], signature);
			}
			// DEFAULT_CHARSET is realized as the ANSI set; any other request comes back as asked.
			call.ret(font.definition[23] == 1 ? 0 : font.definition[23]);
		});
	});
	// GetGlyphOutlineW(dc, character or glyph, format, metrics, size, buffer, matrix): GLYPHMETRICS and, for the bitmap formats, the glyph's
	// coverage over its black box (GGO_BITMAP rows of bits padded to 32, GGO_GRAY2, GRAY4 and GRAY8 rows of 4, 16 and 64 levels padded to
	// four bytes). The box comes from the outline, so the very large fonts programs create to read design metrics measure too. For
	// GGO_NATIVE and GGO_BEZIER the outline itself, and with a matrix other than the identity whatever is asked of the turned glyph.
	registry.add("GetGlyphOutlineW", 7, [=, this](ApiCall &call) {
		guarded(call, 0xffffffffU, [&] {
			auto &dc = require_dc(call, 0);
			// GGO_GLYPH_INDEX: the second argument is a glyph identifier of the selected face instead of a character.
			const bool glyph_index = (call.u32(2) & 0x80) != 0;
			const uint32_t format = call.u32(2) & ~0x180U;
			if (!call[3] || format > 6)
				throw uint32_t(87);
			std::array<float, 4> transform{1, 0, 0, 1};
			bool turned = false;
			if (call[6]) {
				const auto matrix = call.read(call[6], 16);
				const std::array<uint8_t, 16> identity{0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0};
				turned = !std::equal(identity.begin(), identity.end(), matrix.begin());
				for (size_t index = 0; index < 4; ++index) {
					int32_t value;
					std::memcpy(&value, matrix.data() + index * 4, 4);
					transform[index] = float(value) / 65536;
				}
			}
			const bool outlined = format == 2 || format == 3;
			const auto &font = selected_font(dc);
			const uint16_t requested = uint16_t(call.u32(1));
			uint16_t glyph = requested;
			if (!glyph_index) {
				const auto ids = objects.text().logical_glyph_ids(font.definition, std::span<const uint16_t>(&requested, 1));
				glyph = ids.empty() ? 0 : ids[0];
			}
			std::vector<uint8_t> metrics(20, 0);
			const auto put32 = [&](size_t at, int32_t value) { std::memcpy(metrics.data() + at, &value, 4); };
			uint32_t box_width = 1, box_height = 1;
			std::vector<uint8_t> coverage, polygons;
			if (outlined || turned) {
				auto shape = objects.text().glyph_outline(font.definition, requested, glyph_index, transform, format == 3, format && !outlined);
				if (!shape)
					throw uint32_t(120);
				const auto &box = shape->box;
				const bool empty = shape->contours.empty();
				if (!empty) {
					box_width = uint32_t(box.right - box.left);
					box_height = uint32_t(box.bottom - box.top);
				}
				put32(0, int32_t(box_width)); put32(4, int32_t(box_height));
				put32(8, box.left); put32(12, -box.top);
				const int16_t increments[2] = {int16_t(std::clamp(box.advance, -32768, 32767)), int16_t(std::lround(shape->advance.y))};
				std::memcpy(metrics.data() + 16, increments, 4);
				coverage = std::move(shape->coverage);
				if (outlined)
					polygons = glyph_polygons(*shape);
			} else if (glyph_index || glyph) {
				const auto box = objects.text().logical_glyph_box(font.definition, glyph);
				const bool empty = box.right <= box.left || box.bottom <= box.top;
				if (!empty) {
					box_width = uint32_t(box.right - box.left);
					box_height = uint32_t(box.bottom - box.top);
				}
				put32(0, int32_t(box_width)); put32(4, int32_t(box_height));
				put32(8, empty ? 0 : box.left); put32(12, empty ? 0 : -box.top);
				const int16_t increment = int16_t(std::clamp(box.advance, -32768, 32767)), none = 0;
				std::memcpy(metrics.data() + 16, &increment, 2); std::memcpy(metrics.data() + 18, &none, 2);
				if (format && !empty)
					coverage = objects.text().render_glyph_box(font.definition, glyph, box);
			} else {
				// A character the face lacks: measured and drawn through the fallback faces, by rasterizing the character's cell.
				const auto info = objects.text().logical_metrics(font.definition);
				const std::span<const uint16_t> one(&requested, 1);
				const auto advance = objects.text().logical_advances(font.definition, one);
				const int32_t cell = advance.empty() ? 0 : advance.back();
				const int32_t pad = std::max(4, info.height / 2);
				const uint32_t width = uint32_t(cell + 2 * pad), height = uint32_t(std::max(1, info.ascent + info.descent));
				const auto cell_coverage = objects.text().render(font.definition, one, width, height, pad, 0);
				int32_t left = int32_t(width), right = -1, top = int32_t(height), bottom = -1;
				for (uint32_t y = 0; y < height; ++y)
					for (uint32_t x = 0; x < width; ++x)
						if (cell_coverage[size_t(y) * width + x]) {
							left = std::min(left, int32_t(x)); right = std::max(right, int32_t(x));
							top = std::min(top, int32_t(y)); bottom = std::max(bottom, int32_t(y));
						}
				const bool empty = right < 0;
				box_width = empty ? 1 : uint32_t(right - left + 1);
				box_height = empty ? 1 : uint32_t(bottom - top + 1);
				put32(0, int32_t(box_width)); put32(4, int32_t(box_height));
				put32(8, empty ? 0 : left - pad); put32(12, empty ? 0 : info.ascent - top);
				const int16_t increment = int16_t(cell), none = 0;
				std::memcpy(metrics.data() + 16, &increment, 2); std::memcpy(metrics.data() + 18, &none, 2);
				if (!empty) {
					coverage.resize(size_t(box_width) * box_height);
					for (uint32_t y = 0; y < box_height; ++y)
						for (uint32_t x = 0; x < box_width; ++x)
							coverage[size_t(y) * box_width + x] = cell_coverage[size_t(top + y) * width + uint32_t(left) + x];
				}
			}
			call.write(call[3], metrics);
			if (format == 0) {
				call.ret(1);
				return;
			}
			if (outlined) {
				if (call[5] && call.u32(4)) {
					if (call.u32(4) < polygons.size())
						throw uint32_t(122);
					call.write(call[5], polygons);
				}
				call.ret(polygons.size());
				return;
			}
			const uint32_t levels = format == 4 ? 4 : format == 5 ? 16 : 64;
			const uint32_t stride = format == 1 ? ((box_width + 31) / 32) * 4 : (box_width + 3) & ~3U;
			std::vector<uint8_t> bitmap(coverage.empty() ? 0 : size_t(stride) * box_height, 0);
			for (uint32_t y = 0; !coverage.empty() && y < box_height; ++y)
				for (uint32_t x = 0; x < box_width; ++x) {
					const uint8_t value = coverage[size_t(y) * box_width + x];
					if (format == 1) {
						if (value >= 128)
							bitmap[size_t(y) * stride + x / 8] |= uint8_t(0x80 >> (x % 8));
					} else {
						bitmap[size_t(y) * stride + x] = uint8_t((value * levels + 127) / 255);
					}
				}
			if (!call[5] || !call.u32(4)) {
				call.ret(bitmap.size());
				return;
			}
			if (call.u32(4) < bitmap.size())
				throw uint32_t(122);
			call.write(call[5], bitmap);
			call.ret(bitmap.size());
		});
	});
	// GetFontData(dc, table, offset, buffer, size): a table of the font file the selected font uses, its tag in file order (the bytes of
	// "hhea" as they read); without a buffer the length from the offset. Table 0 is the whole file, and 'ttcf' the whole file of a
	// TrueType collection, as a program that embeds or renders the font itself reads it. Table 0 of a face inside a collection would be
	// that face's own part of the file, which is not handed out: GDI_ERROR, as for a table the font does not have.
	registry.add("GetFontData", 5, [=, this](ApiCall &call) {
		guarded(call, 0xffffffffU, [&] {
			auto &dc = require_dc(call, 0);
			const uint32_t tag = call.u32(1);
			std::vector<uint8_t> table;
			if (tag == 0 || tag == 0x66637474U) {
				bool collection = false;
				table = objects.text().logical_file(selected_font(dc).definition, collection);
				if (collection != (tag != 0))
					table.clear();
			} else
				table = objects.text().logical_table(selected_font(dc).definition, __builtin_bswap32(tag));
			const uint32_t offset = call.u32(2);
			if (table.empty() || offset > table.size()) {
				call.fail(1, 0xffffffffU);
				return;
			}
			const size_t available = table.size() - offset;
			if (!call[3] || !call.u32(4)) {
				call.ret(available);
				return;
			}
			const size_t count = std::min<size_t>(available, call.u32(4));
			call.write(call[3], std::span<const uint8_t>(table.data() + offset, count));
			call.ret(count);
		});
	});
	// No font is linked to another one for characters it lacks, and there are no characters of the user's own.
	registry.add("FontIsLinked", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("EnableEUDC", 1, [](ApiCall &call) { call.ret(0); });
	// GetKerningPairs(dc, count, KERNINGPAIR array): how many pairs the font has without an array. The single-byte form leaves out the
	// characters the code page of the font lacks.
	const auto kerning_pairs = [=, this](ApiCall &call, bool narrow) {
		guarded(call, 0, [&] {
			if (call[2] && !call.u32(1))
				throw uint32_t(87);
			const auto &definition = selected_font(require_dc(call, 0)).definition;
			auto pairs = objects.text().logical_kerning(definition);
			if (narrow) {
				const auto set = std::find_if(std::begin(character_sets), std::end(character_sets), [&](const auto &own) { return own.charset == definition[23]; });
				const uint32_t page = set == std::end(character_sets) || set->bit == 31 ? system_ansi_page() : set->code_page;
				std::map<uint16_t, uint16_t> bytes;
				for (uint32_t byte = 32; byte < 256; ++byte)
					if (const auto wide = from_ansi(std::string(1, char(byte)), page); wide.size() == 1)
						bytes.emplace(uint16_t(wide[0]), uint16_t(byte));
				std::erase_if(pairs, [&](auto &pair) {
					const auto first = bytes.find(pair.first), second = bytes.find(pair.second);
					if (first == bytes.end() || second == bytes.end())
						return true;
					pair.first = first->second;
					pair.second = second->second;
					return false;
				});
			}
			if (!call[2]) {
				call.ret(pairs.size());
				return;
			}
			const size_t count = std::min<size_t>(pairs.size(), call.u32(1));
			for (size_t i = 0; i < count; ++i) {
				call.store<uint16_t>(call[2] + i * 8, pairs[i].first);
				call.store<uint16_t>(call[2] + i * 8 + 2, pairs[i].second);
				call.store<int32_t>(call[2] + i * 8 + 4, pairs[i].amount);
			}
			call.ret(count);
		});
	};
	registry.add("GetKerningPairsW", 3, [=](ApiCall &call) { kerning_pairs(call, false); });
	for (const char *name : {"GetKerningPairsA", "GetKerningPairs"})
		registry.add(name, 3, [=](ApiCall &call) { kerning_pairs(call, true); });
	// GetOutlineTextMetricsW(dc, size, OUTLINETEXTMETRICW): the text metrics inside, the em square of the font's design units, the
	// underline and strikeout lines in pixels, and the names after the structure, which its name fields locate.
	registry.add("GetOutlineTextMetricsW", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto &font = selected_font(dc);
			const auto info = objects.text().logical_metrics(font.definition);
			const size_t width = call.pointer_width(), base = width == 4 ? 216 : 232;
			std::u16string face;
			for (size_t at = 28; at + 1 < font.definition.size() && face.size() < 32; at += 2) {
				const char16_t character = char16_t(font.definition[at] | font.definition[at + 1] << 8);
				if (!character)
					break;
				face.push_back(character);
			}
			const std::u16string names[4] = {face, face, u"Regular", face};
			size_t total = base;
			for (const auto &name : names)
				total += (name.size() + 1) * 2;
			if (!call[2]) {
				call.ret(total);
				return;
			}
			// A buffer that only holds the structure, as GDI+ passes, gets the structure; the names that do not fit are left out.
			if (call.u32(1) < base)
				throw uint32_t(87);
			std::vector<uint8_t> bytes(total, 0);
			const auto put32 = [&](size_t at, int32_t value) { std::memcpy(bytes.data() + at, &value, 4); };
			put32(0, int32_t(total));
			put32(4, info.height); put32(8, info.ascent); put32(12, info.descent); put32(16, info.internal_leading);
			put32(20, info.external_leading); put32(24, info.average_width); put32(28, info.maximum_width);
			uint32_t weight;
			std::memcpy(&weight, font.definition.data() + 16, 4);
			put32(32, int32_t(weight ? weight : 400));
			put32(40, 96); put32(44, 96);
			const uint16_t characters[4] = {info.first, info.last, info.default_character, info.break_character};
			std::memcpy(bytes.data() + 48, characters, 8);
			bytes[56] = font.definition[20]; bytes[57] = font.definition[21]; bytes[58] = font.definition[22]; bytes[59] = info.pitch;
			bytes[60] = font.definition[23] == 1 ? 0 : font.definition[23];
			const int32_t em = std::max<int32_t>(info.height - info.internal_leading, 1);
			put32(76, (weight >= 700 ? 0x20 : 0) | (font.definition[20] ? 1 : 0) | 0x40);
			const uint32_t design_em = objects.text().logical_units_per_em(font.definition);
			put32(84, 1); put32(96, design_em ? int32_t(design_em) : em);
			put32(100, info.ascent); put32(104, -info.descent); put32(108, info.external_leading);
			put32(112, em * 7 / 10); put32(116, em / 2);
			put32(120, 0); put32(124, info.ascent); put32(128, info.maximum_width); put32(132, -info.descent);
			put32(136, info.ascent); put32(140, -info.descent); put32(144, info.external_leading); put32(148, 9);
			put32(152, em * 2 / 3); put32(156, em * 2 / 3); put32(160, 0); put32(164, em / 7);
			put32(168, em * 2 / 3); put32(172, em * 2 / 3); put32(176, 0); put32(180, em * 3 / 8);
			const int32_t line = std::max(1, em / 14);
			put32(184, line); put32(188, em * 3 / 10); put32(192, line); put32(196, -std::max(1, em / 10));
			size_t at = base;
			for (size_t index = 0; index < 4; ++index) {
				const uint64_t offset = at;
				std::memcpy(bytes.data() + 200 + index * width, &offset, width);
				std::memcpy(bytes.data() + at, names[index].data(), names[index].size() * 2);
				at += (names[index].size() + 1) * 2;
			}
			bytes.resize(std::min<size_t>(total, call.u32(1)));
			call.write(call[2], bytes);
			call.ret(bytes.size());
		});
	});
	registry.add("GetTextMetricsA", 2, [=](ApiCall &call) { text_metrics(call, true); });
	// The ANSI forms take the bytes of a range, each a character of the ANSI code page.
	for (const auto &[name, wide] : {std::pair{"GetCharWidthW", true}, {"GetCharWidth32W", true}, {"GetCharWidthA", false}, {"GetCharWidth32A", false}})
	registry.add(name, 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto &font = selected_font(dc);
			const uint32_t first = call.u32(1), last = call.u32(2);
			if (last < first || last - first > (wide ? 65535U : 255U))
				throw uint32_t(87);
			for (uint32_t c = first; c <= last; ++c) {
				const uint16_t unit = wide ? uint16_t(c) : uint16_t(from_ansi(std::string(1, char(c)), system_ansi_page()).at(0));
				const auto advance = measured_advances(font.definition, std::span<const uint16_t>(&unit, 1));
				call.store<int32_t>(call[3] + uint64_t(c - first) * 4, advance.empty() ? 0 : advance[0]);
			}
			call.ret(1);
		});
	});
	for (const bool narrow : {false, true})
	registry.add(narrow ? "GetCharABCWidthsA" : "GetCharABCWidthsW", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto &font = selected_font(dc);
			const uint32_t first = call.u32(1), last = call.u32(2);
			if (last < first || (narrow ? last > 255 : last - first > 65535))
				throw uint32_t(87);
			for (uint32_t c = first; c <= last; ++c) {
				const uint16_t unit = narrow ? uint16_t(from_ansi(std::string(1, char(c)), system_ansi_page()).at(0)) : uint16_t(c);
				const auto advance = measured_advances(font.definition, std::span<const uint16_t>(&unit, 1));
				// ABC spacing: no side bearings, so the whole advance is the glyph body.
				const uint64_t at = call[3] + uint64_t(c - first) * 12;
				call.store<int32_t>(at, 0);
				call.store<uint32_t>(at + 4, uint32_t(advance.empty() ? 0 : advance[0]));
				call.store<int32_t>(at + 8, 0);
			}
			call.ret(1);
		});
	});
	// Glyph indices are the selected face's own, the ones its cmap table gives: programs that read that table themselves (Qt, Skia,
	// HarfBuzz) compute the same numbers, which ExtTextOutW with ETO_GLYPH_INDEX draws and the glyph measurements below measure. With
	// GGI_MARK_NONEXISTING_GLYPHS a character the face lacks is 0xffff instead of the missing glyph.
	for (const bool narrow : {false, true})
		registry.add(narrow ? "GetGlyphIndicesA" : "GetGlyphIndicesW", 5, [=, this](ApiCall &call) {
			guarded(call, 0xffffffffU, [&] {
				const int32_t count = call.i32(2);
				if (count < 0 || !call[1] || !call[3])
					throw uint32_t(87);
				auto &dc = require_dc(call, 0);
				const auto text = widen(call, call[1], count, narrow);
				auto ids = objects.text().logical_glyph_ids(selected_font(dc).definition, to_units(text));
				if (call.u32(4) & 1)
					for (auto &id : ids)
						if (!id)
							id = 0xffff;
				std::vector<uint8_t> bytes(ids.size() * 2);
				std::memcpy(bytes.data(), ids.data(), bytes.size());
				call.write(call[3], bytes);
				call.ret(uint32_t(ids.size()));
			});
		});
	// The fonts here are laid out one glyph per character, left to right, without kerning or shaping, so no font needs anything
	// GetCharacterPlacement would do: the answer is no flags, and GCP_ERROR for a handle that is no device context.
	registry.add("GetFontLanguageInfo", 1, [=, this](ApiCall &call) {
		guarded(call, 0x8000, [&] {
			selected_font(require_dc(call, 0));
			call.ret(0);
		});
	});
	// GetCharacterPlacement(dc, string, count, maximum extent, GCP_RESULTS, flags): the left-to-right layout every other text call here
	// uses, one glyph per character in reading order, each with its advance and the caret position before it. The arrays are as long as
	// the results' nGlyphs says; GCP_MAXEXTENT stops nMaxFit at the first character that would cross the maximum extent. The answer is
	// the extent of the whole string, its width in the low word and its height in the high one.
	for (const bool narrow : {false, true})
		registry.add(narrow ? "GetCharacterPlacementA" : "GetCharacterPlacementW", 6, [=, this](ApiCall &call) {
			guarded(call, 0, [&] {
				auto &dc = require_dc(call, 0);
				const auto &font = selected_font(dc);
				const int32_t count = call.i32(2), max_extent = call.i32(3);
				if (count < 0 || (count && !call[1]))
					throw uint32_t(87);
				const auto text = count ? widen(call, call[1], count, narrow) : std::u16string();
				const auto cumulative = text.empty() ? std::vector<int32_t>() : measured_advances(font.definition, to_units(text));
				const int32_t total = cumulative.empty() ? 0 : cumulative.back();
				const int32_t height = objects.text().logical_metrics(font.definition).height;
				// The glyphs are the face's own indices, as GetGlyphIndicesW gives them and ExtTextOutW with ETO_GLYPH_INDEX draws them.
				const auto ids = text.empty() ? std::vector<uint16_t>() : objects.text().logical_glyph_ids(font.definition, to_units(text));
				if (const uint64_t results = call[4]) {
					const size_t width = call.pointer_width(), first = width == 8 ? 8 : 4;
					const auto pointer = [&](size_t index) {
						return width == 8 ? call.load<uint64_t>(results + first + index * 8) : uint64_t(call.load<uint32_t>(results + first + index * 4));
					};
					const uint64_t out = pointer(0), order = pointer(1), dx = pointer(2), caret = pointer(3), glyphs = pointer(5);
					const uint64_t glyph_count = results + first + 6 * width;
					const size_t set = std::min<size_t>(text.size(), call.load<uint32_t>(glyph_count));
					for (size_t index = 0; index < set; ++index) {
						const int32_t before = index ? cumulative[index - 1] : 0;
						if (out) {
							if (narrow)
								call.store<uint8_t>(out + index, call.load<uint8_t>(call[1] + index));
							else
								call.store<uint16_t>(out + index * 2, uint16_t(text[index]));
						}
						if (order)
							call.store<uint32_t>(order + index * 4, uint32_t(index));
						if (dx)
							call.store<int32_t>(dx + index * 4, cumulative[index] - before);
						if (caret)
							call.store<int32_t>(caret + index * 4, before);
						if (glyphs)
							call.store<uint16_t>(glyphs + index * 2, index < ids.size() ? ids[index] : uint16_t(0));
					}
					int32_t fit = int32_t(set);
					if (call.u32(5) & 0x100000U)
						for (size_t index = 0; index < set; ++index)
							if (cumulative[index] > max_extent) {
								fit = int32_t(index);
								break;
							}
					call.store<uint32_t>(glyph_count, uint32_t(set));
					call.store<int32_t>(glyph_count + 4, fit);
				}
				call.ret((uint32_t(height) << 16) | (uint32_t(total) & 0xffff));
			});
		});
	// GetCharABCWidthsI(dc, first glyph, count, glyph array, ABC) and GetCharWidthI(dc, first glyph, count, glyph array, widths).
	for (const bool abc : {true, false})
		registry.add(abc ? "GetCharABCWidthsI" : "GetCharWidthI", 5, [=, this](ApiCall &call) {
			guarded(call, 0, [&] {
				auto &dc = require_dc(call, 0);
				const auto &font = selected_font(dc);
				const uint32_t first = call.u32(1), count = call.u32(2);
				if (!call[4] || count > 65536)
					throw uint32_t(87);
				for (uint32_t index = 0; index < count; ++index) {
					const uint16_t glyph = call[3] ? call.load<uint16_t>(call[3] + uint64_t(index) * 2) : uint16_t(first + index);
					const auto advance = objects.text().logical_glyph_advances(font.definition, std::span<const uint16_t>(&glyph, 1));
					const int32_t width = advance.empty() ? 0 : advance[0];
					if (abc) {
						const uint64_t at = call[4] + uint64_t(index) * 12;
						call.store<int32_t>(at, 0);
						call.store<uint32_t>(at + 4, uint32_t(width));
						call.store<int32_t>(at + 8, 0);
					} else {
						call.store<int32_t>(call[4] + uint64_t(index) * 4, width);
					}
				}
				call.ret(1);
			});
		});
	registry.add("GetCharWidthInfo", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			require_dc(call, 0);
			// CHAR_WIDTH_INFO: left bearing, right bearing, and the run width in device units.
			call.store<int32_t>(call[1], 0);
			call.store<int32_t>(call[1] + 4, 0);
			call.store<int32_t>(call[1] + 8, 0);
			call.ret(1);
		});
	});
	registry.add("GdiGetCharDimensions", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto &font = selected_font(dc);
			const auto info = objects.text().logical_metrics(font.definition);
			static const std::u16string alphabet = u"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
			const auto cumulative = measured_advances(font.definition, to_units(alphabet));
			if (call[1]) {
				std::vector<uint8_t> bytes(60, 0);
				const auto put32 = [&](size_t at, int32_t value) { std::memcpy(bytes.data() + at, &value, 4); };
				put32(0, info.height); put32(4, info.ascent); put32(8, info.descent); put32(20, info.average_width); put32(24, info.maximum_width);
				call.write(call[1], bytes);
			}
			if (call[2])
				call.store<int32_t>(call[2], info.height);
			call.ret(uint64_t((cumulative.back() / 26 + 1) / 2));
		});
	});

	// ---- fonts ----
	const auto add_font = [this](const std::array<uint8_t, 92> &definition) {
		DesktopFont font;
		font.definition = definition;
		const auto handle = objects.add(font);
		if (!handle)
			throw uint32_t(8);
		return handle;
	};
	// The structure of the extended forms begins with the font, and its design vector is for fonts of several masters alone.
	for (const char *name : {"CreateFontIndirectExW", "CreateFontIndirectExA"})
		registry.add(name, 1, [name, &registry](ApiCall &call) { registry.handler(name[20] == 'W' ? "CreateFontIndirectW" : "CreateFontIndirectA")(call); });
	registry.add("CreateFontIndirectW", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto bytes = call.read(call[0], 92);
			std::array<uint8_t, 92> definition{};
			std::copy(bytes.begin(), bytes.end(), definition.begin());
			call.ret(add_font(definition));
		});
	});
	registry.add("CreateFontIndirectA", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto bytes = call.read(call[0], 60);
			std::array<uint8_t, 92> definition{};
			std::copy(bytes.begin(), bytes.begin() + 28, definition.begin());
			std::string face;
			for (size_t i = 0; i < 32 && bytes[28 + i]; ++i)
				face.push_back(char(bytes[28 + i]));
			const auto wide = from_ansi(face, system_ansi_page());
			for (size_t i = 0; i < std::min<size_t>(wide.size(), 31); ++i) {
				definition[28 + i * 2] = uint8_t(wide[i]);
				definition[29 + i * 2] = uint8_t(wide[i] >> 8);
			}
			call.ret(add_font(definition));
		});
	});
	registry.add("CreateFontW", 14, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			std::array<uint8_t, 92> definition{};
			const auto put32 = [&](size_t at, int32_t value) { std::memcpy(definition.data() + at, &value, 4); };
			put32(0, call.i32(0)); put32(4, call.i32(1)); put32(8, call.i32(2)); put32(12, call.i32(3)); put32(16, call.i32(4));
			definition[20] = uint8_t(call.u32(5)); definition[21] = uint8_t(call.u32(6)); definition[22] = uint8_t(call.u32(7));
			definition[23] = uint8_t(call.u32(8)); definition[24] = uint8_t(call.u32(9)); definition[25] = uint8_t(call.u32(10));
			definition[26] = uint8_t(call.u32(11)); definition[27] = uint8_t(call.u32(12));
			if (call[13]) {
				const auto face = call.wide(call[13], 64);
				for (size_t i = 0; i < std::min<size_t>(face.size(), 31); ++i) {
					definition[28 + i * 2] = uint8_t(face[i]);
					definition[29 + i * 2] = uint8_t(face[i] >> 8);
				}
			}
			call.ret(add_font(definition));
		});
	});
	registry.add("CreateFontA", 14, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			std::array<uint8_t, 92> definition{};
			const auto put32 = [&](size_t at, int32_t value) { std::memcpy(definition.data() + at, &value, 4); };
			put32(0, call.i32(0)); put32(4, call.i32(1)); put32(8, call.i32(2)); put32(12, call.i32(3)); put32(16, call.i32(4));
			definition[20] = uint8_t(call.u32(5)); definition[21] = uint8_t(call.u32(6)); definition[22] = uint8_t(call.u32(7));
			definition[23] = uint8_t(call.u32(8)); definition[24] = uint8_t(call.u32(9)); definition[25] = uint8_t(call.u32(10));
			definition[26] = uint8_t(call.u32(11)); definition[27] = uint8_t(call.u32(12));
			if (call[13]) {
				const auto narrow = call.narrow(call[13], 64);
				const std::u16string face(narrow.begin(), narrow.end());
				for (size_t i = 0; i < std::min<size_t>(face.size(), 31); ++i) {
					definition[28 + i * 2] = uint8_t(face[i]);
					definition[29 + i * 2] = uint8_t(face[i] >> 8);
				}
			}
			call.ret(add_font(definition));
		});
	});
	// The bundled families stand for the common Windows faces, and the fonts installed in the prefix follow under their own names.
	registry.add("EnumFontFamiliesExW", 5, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			require_dc(call, 0);
			std::u16string wanted;
			int charset = 1;
			if (call[1]) {
				charset = call.read(call[1] + 23, 1)[0];
				const auto bytes = call.read(call[1] + 28, 64);
				for (size_t i = 0; i < 32; ++i) {
					const char16_t c = char16_t(bytes[i * 2] | (bytes[i * 2 + 1] << 8));
					if (!c)
						break;
					wanted.push_back(c);
				}
			}
			if (!call[2]) {
				call.ret(0);
				return;
			}
			// A process without a way to call back into its code enumerates no family rather than fail.
			if (!invoke) {
				call.ret(1);
				return;
			}
			uint64_t result = 1;
			const auto scratch_size = uint64_t(4096);
			const auto scratch = process.map_memory(scratch_size, PROT_READ | PROT_WRITE);
			try {
				for (const auto &family : enumerable_families(wanted)) {
					for (const auto &script : enumerated_scripts(family, charset, call[4] == once_marker)) {
						// ENUMLOGFONTEXW (LOGFONTW, full name, style, script) followed by NEWTEXTMETRICEXW.
						std::vector<uint8_t> record(512, 0);
						describe_family(record, 348, family, false, script.charset);
						const auto put_text = [&](size_t at, std::u16string_view text, size_t limit) {
							for (size_t i = 0; i < std::min(text.size(), limit); ++i) {
								record[at + i * 2] = uint8_t(text[i]);
								record[at + i * 2 + 1] = uint8_t(text[i] >> 8);
							}
						};
						put_text(28, family.name, 31);
						put_text(92, family.name, 63);
						put_text(92 + 128, style_of(family), 31);
						put_text(92 + 192, script.script, 31);
						call.write(scratch, record);
						const uint64_t arguments[] = {scratch, scratch + 348, 4, call[3]};
						const auto outcome = invoke(call[2], arguments);
						if (outcome.stop != NativeStop::returned)
							throw outcome;
						result = outcome.value;
						if (!uint32_t(outcome.value))
							break;
					}
					if (!uint32_t(result))
						break;
				}
			} catch (...) {
				process.unmap_memory(scratch);
				throw;
			}
			process.unmap_memory(scratch);
			call.ret(uint32_t(result));
		});
	});
	// EnumFontFamiliesW and EnumFontFamiliesA(dc, family, procedure, parameter): the extended form for that family, or for every family
	// when none is named, in any character set.
	const auto enumerate_families = [=, this, &registry](ApiCall &call, bool ansi) {
		guarded(call, 0, [&] {
			const auto extended = registry.find(ansi ? "EnumFontFamiliesExA" : "EnumFontFamiliesExW");
			const size_t size = ansi ? 60 : 92;
			std::vector<uint8_t> logical(size, 0);
			logical[23] = 1;
			if (call[1]) {
				if (ansi) {
					const auto face = call.narrow(call[1], 32);
					std::memcpy(logical.data() + 28, face.data(), std::min<size_t>(face.size(), 31));
				} else {
					const auto face = call.wide(call[1], 32);
					for (size_t i = 0; i < std::min<size_t>(face.size(), 31); ++i) {
						logical[28 + i * 2] = uint8_t(face[i]);
						logical[29 + i * 2] = uint8_t(face[i] >> 8);
					}
				}
			}
			const auto block = process.map_memory(4096, PROT_READ | PROT_WRITE);
			try {
				call.write(block, logical);
				ApiCall inner(call.process, call.environment, {call[0], block, call[2], call[3], once_marker});
				extended->second(inner);
				process.unmap_memory(block);
				call.ret(inner.result);
			} catch (...) {
				process.unmap_memory(block);
				throw;
			}
		});
	};
	registry.add("EnumFontFamiliesW", 4, [enumerate_families](ApiCall &call) { enumerate_families(call, false); });
	// EnumFontsW is the older form with the same records and callback.
	registry.add("EnumFontsW", 4, [enumerate_families](ApiCall &call) { enumerate_families(call, false); });
	registry.add("EnumFontFamiliesA", 4, [enumerate_families](ApiCall &call) { enumerate_families(call, true); });
	// The ANSI form hands the callback ENUMLOGFONTEXA records: a 60-byte LOGFONTA, then the full name, the style and the script as bytes.
	registry.add("EnumFontFamiliesExA", 5, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			require_dc(call, 0);
			std::string wanted;
			int charset = 1;
			if (call[1]) {
				charset = call.read(call[1] + 23, 1)[0];
				const auto bytes = call.read(call[1] + 28, 32);
				for (size_t i = 0; i < 32 && bytes[i]; ++i)
					wanted.push_back(char(bytes[i]));
			}
			if (!call[2]) {
				call.ret(0);
				return;
			}
			uint64_t result = 1;
			const auto scratch = process.map_memory(4096, PROT_READ | PROT_WRITE);
			try {
				for (const auto &family : enumerable_families(from_ansi(wanted, system_ansi_page()))) {
					const auto name = to_ansi(family.name, system_ansi_page());
					for (const auto &script : enumerated_scripts(family, charset, call[4] == once_marker)) {
						// ENUMLOGFONTEXA (LOGFONTA, full name, style, script) followed by NEWTEXTMETRICEXA.
						std::vector<uint8_t> record(512, 0);
						describe_family(record, 256, family, true, script.charset);
						const auto style = to_ansi(style_of(family), system_ansi_page());
						const auto script_name = to_ansi(script.script, system_ansi_page());
						std::memcpy(record.data() + 28, name.data(), std::min<size_t>(name.size(), 31));
						std::memcpy(record.data() + 60, name.data(), std::min<size_t>(name.size(), 63));
						std::memcpy(record.data() + 124, style.data(), std::min<size_t>(style.size(), 31));
						std::memcpy(record.data() + 156, script_name.data(), std::min<size_t>(script_name.size(), 31));
						call.write(scratch, record);
						const uint64_t arguments[] = {scratch, scratch + 256, 4, call[3]};
						const auto outcome = invoke(call[2], arguments);
						if (outcome.stop != NativeStop::returned)
							throw outcome;
						result = outcome.value;
						if (!uint32_t(outcome.value))
							break;
					}
					if (!uint32_t(result))
						break;
				}
			} catch (...) {
				process.unmap_memory(scratch);
				throw;
			}
			process.unmap_memory(scratch);
			call.ret(uint32_t(result));
		});
	});
	// ---- Uniscribe ----
	// SCRIPT_ANALYSIS, two words: the script and the direction of a run, and its SCRIPT_STATE.
	struct ScriptAnalysis {
		enum : uint16_t { right = 0x400, layout_right = 0x800, link_before = 0x1000, link_after = 0x2000, logical_order = 0x4000 };
		enum : uint16_t { level = 0x1f, override_direction = 0x20, no_swapping = 0x40, substitutes_digits = 0x100, arabic_numbers = 0x800 };
		uint16_t run = 0, state = 0;
		uint16_t script() const { return run & 0x3ff; }
		TextItem item() const
		{
			TextItem made;
			made.script = script();
			made.level = state & level;
			made.right = run & right;
			return made;
		}
		// Whether the glyphs come in the opposite order of the characters.
		bool reversed() const { return (run & right) && !(run & logical_order); }
	};
	const auto load_analysis = [](const ApiCall &call, uint64_t address) {
		return address ? ScriptAnalysis{call.load<uint16_t>(address), call.load<uint16_t>(address + 2)} : ScriptAnalysis{};
	};
	// SCRIPT_CONTROL and SCRIPT_STATE as settings; none unless a program gives both.
	enum ScriptControl : uint32_t {
		context_digits = 0x10000, link_string_before = 0x80000, link_string_after = 0x100000, neutral_override = 0x200000,
		numeric_override = 0x400000, merge_neutral_items = 0x1000000
	};
	const auto text_settings = [](uint32_t control, uint16_t state) {
		TextItemSettings settings;
		settings.level = state & ScriptAnalysis::level;
		settings.overridden = state & ScriptAnalysis::override_direction;
		settings.arabic_numbers = state & ScriptAnalysis::arabic_numbers;
		settings.national_digits = state & ScriptAnalysis::substitutes_digits;
		settings.digits_by_context = control & context_digits;
		settings.language = uint16_t(control);
		settings.numbers_apart = control & numeric_override;
		settings.neutrals_apart = control & neutral_override;
		settings.merge_neutrals = control & merge_neutral_items;
		return settings;
	};
	// A string analysis keeps the place of every character measured with the font selected when it was made, which is what the edit
	// control needs for alignment, caret placement and hit testing.
	struct ScriptString {
		uint64_t dc = 0;
		std::u16string text;
		std::vector<int32_t> position;
		uint64_t block = 0;
		// Where each character stands from the left, when the line has text from the right or runs from there.
		bool ordered = false, from_right = false;
		// SSA_BREAK, without which the line has no places to break at.
		bool breaks = false;
		std::vector<uint8_t> levels;
		std::vector<int32_t> left;
		// The glyph of each character, counted from the left.
		std::vector<uint32_t> glyphs;
		int32_t width(size_t index) const { return position[index + 1] - position[index]; }
		bool right(size_t index) const { return ordered && (levels[index] & 1); }
		// The edge a character begins at, or the one it ends at.
		int32_t edge(size_t index, bool end) const
		{
			if (!ordered)
				return position[index + end];
			return left[index] + (end != right(index) ? width(index) : 0);
		}
	};
	const auto strings = std::make_shared<std::map<uint64_t, ScriptString>>();
	const auto next_string = std::make_shared<uint64_t>(0x5c0000);
	const auto find_string = [strings](uint64_t handle) -> ScriptString * {
		const auto found = strings->find(handle);
		return found == strings->end() ? nullptr : &found->second;
	};
	registry.add("ScriptStringAnalyse", 13, [=, this](ApiCall &call) {
		try {
			auto &dc = require_dc(call, 0);
			// Uniscribe measures in logical units; ScriptStringOut converts what it draws.
			selected_font(dc);
			const auto &font = *objects.font(dc.font);
			const int32_t length = call.i32(2), charset = call.i32(4);
			const uint32_t flags = call.u32(5);
			if (length <= 0 || length > 65536 || !call[1] || !call[12]) {
				call.ret(0x80070057);
				return;
			}
			ScriptString entry;
			entry.dc = call[0];
			entry.breaks = flags & 0x40;
			if (flags & 1) {
				const auto character = call.read(call[1], 2);
				entry.text.assign(size_t(length), char16_t(character[0] | (character[1] << 8)));
			} else {
				entry.text = widen(call, call[1], length, charset != -1);
			}
			const auto cumulative = measured_advances(font.definition, to_units(entry.text));
			std::vector<int32_t> tabs;
			int32_t scale = 0, origin = 0;
			if ((flags & 2) && call[10]) {
				const auto count = call.load<int32_t>(call[10]);
				// SCRIPT_TABDEF: the count, the scale, the stops' address and the origin, after the address at the program's width.
				scale = call.load<int32_t>(call[10] + 4);
				origin = call.load<int32_t>(call[10] + 8 + call.pointer_width());
				const auto stops = call.load_pointer(call[10] + 8);
				for (int32_t i = 0; i < count && i < 64 && stops; ++i)
					tabs.push_back(call.load<int32_t>(stops + uint64_t(i) * 4));
			}
			int32_t tab_default = 0;
			if (flags & 2)
				tab_default = 8 * std::max(1, int32_t(measured_advances(font.definition, to_units(u"0")).back()));
			entry.position.assign(1, 0);
			for (size_t i = 0; i < entry.text.size(); ++i) {
				const int32_t at = entry.position.back();
				int32_t advance = cumulative[i] - (i ? cumulative[i - 1] : 0);
				if ((flags & 2) && entry.text[i] == u'\t') {
					const auto unit = [&](int32_t value) { return scale ? int32_t(int64_t(value) * scale / 4) : value; };
					int32_t stop = 0;
					bool found = false;
					if (tabs.size() > 1) {
						for (const auto value : tabs)
							if (origin + unit(value) > at) { stop = origin + unit(value); found = true; break; }
					}
					if (!found) {
						const int32_t step = tabs.size() == 1 ? std::max(1, unit(tabs[0])) : tab_default;
						stop = origin + ((at - origin) / step + 1) * step;
					}
					advance = std::max(0, stop - at);
				}
				entry.position.push_back(at + advance);
			}
			TextItemSettings settings;
			if (call[8] && call[9])
				settings = text_settings(call.load<uint32_t>(call[8]), call.load<uint16_t>(call[9]));
			// SSA_RTL.
			if (flags & 0x100)
				settings.level |= 1;
			const auto divided = divide_text(entry.text, &settings);
			entry.ordered = divided.ordered && (settings.level || std::any_of(divided.items.begin(), divided.items.end(), [](const TextItem &item) { return item.level != 0; }));
			entry.from_right = settings.level & 1;
			if (entry.ordered) {
				for (size_t i = 0; i < divided.items.size(); ++i)
					entry.levels.resize(i + 1 < divided.items.size() ? divided.items[i + 1].first : entry.text.size(), divided.items[i].level);
				entry.left.resize(entry.text.size());
				int32_t x = 0;
				for (const auto index : visual_order(entry.levels)) {
					entry.left[size_t(index)] = x;
					x += entry.width(size_t(index));
				}
			}
			auto seen = visual_text(entry.text, settings, has_character(font.definition)).glyphs;
			if (!entry.ordered)
				std::stable_sort(seen.begin(), seen.end(), [](const ShapedGlyph &a, const ShapedGlyph &b) { return a.first < b.first; });
			// The characters of a cluster share its glyph, but a mark over it has one of its own.
			entry.glyphs.resize(entry.text.size());
			std::vector<size_t> begun(entry.text.size());
			for (size_t i = 0; i < seen.size(); ++i)
				for (size_t at = seen[i].first; at < std::min(entry.text.size(), seen[i].first + std::max<size_t>(1, seen[i].count)); ++at)
					if (seen[i].first >= begun[at]) {
						begun[at] = seen[i].first;
						entry.glyphs[at] = uint32_t(i);
					}
			entry.block = process.map_memory((12 + entry.text.size() + 4095) & ~size_t(4095), PROT_READ | PROT_WRITE);
			call.store<int32_t>(entry.block, entry.position.back());
			call.store<int32_t>(entry.block + 4, objects.text().logical_metrics(font.definition).height);
			call.store<int32_t>(entry.block + 8, int32_t(entry.text.size()));
			call.write(entry.block + 12, line_breaks(entry.text, settings));
			const auto handle = (*next_string)++;
			strings->emplace(handle, std::move(entry));
			call.store_pointer(call[12], handle);
			call.ret(0);
		} catch (const uint32_t &) {
			call.ret(0x80070006);
		}
	});
	registry.add("ScriptStringFree", 1, [=, this](ApiCall &call) {
		if (!call[0]) {
			call.ret(0x80070057);
			return;
		}
		const auto handle = call.load_pointer(call[0]);
		const auto found = strings->find(handle);
		if (found == strings->end()) {
			call.ret(0x80070057);
			return;
		}
		if (found->second.block)
			process.unmap_memory(found->second.block);
		strings->erase(found);
		call.store_pointer(call[0], 0);
		call.ret(0);
	});
	registry.add("ScriptString_pSize", 1, [=](ApiCall &call) {
		const auto *entry = find_string(call[0]);
		call.ret(entry ? entry->block : 0);
	});
	registry.add("ScriptString_pcOutChars", 1, [=](ApiCall &call) {
		const auto *entry = find_string(call[0]);
		call.ret(entry ? entry->block + 8 : 0);
	});
	// Where each character of an analysed string is seen, counted from the left.
	registry.add("ScriptStringGetOrder", 2, [=](ApiCall &call) {
		const auto *entry = find_string(call[0]);
		if (!entry || !call[1]) {
			call.ret(0x80070057);
			return;
		}
		for (size_t i = 0; i < entry->glyphs.size(); ++i)
			call.store<uint32_t>(call[1] + uint64_t(i) * 4, entry->glyphs[i]);
		call.ret(0);
	});
	registry.add("ScriptString_pLogAttr", 1, [=](ApiCall &call) {
		const auto *entry = find_string(call[0]);
		call.ret(entry && entry->breaks ? entry->block + 12 : 0);
	});
	registry.add("ScriptStringValidate", 1, [=](ApiCall &call) { call.ret(find_string(call[0]) ? 0 : 0x80070057); });
	registry.add("ScriptStringGetLogicalWidths", 2, [=](ApiCall &call) {
		const auto *entry = find_string(call[0]);
		if (!entry || !call[1]) {
			call.ret(0x80070057);
			return;
		}
		for (size_t i = 0; i < entry->text.size(); ++i)
			call.store<int32_t>(call[1] + i * 4, entry->position[i + 1] - entry->position[i]);
		call.ret(0);
	});
	registry.add("ScriptStringCPtoX", 4, [=](ApiCall &call) {
		const auto *entry = find_string(call[0]);
		if (!entry || !call[3]) {
			call.ret(0x80070057);
			return;
		}
		const int32_t index = call.i32(1);
		const bool trailing = call.u32(2) != 0;
		const int32_t count = int32_t(entry->text.size());
		// The trailing edge of the position before the first character is where the string starts, as the edit control asks.
		if (index < -1 || index > count || (index == -1 && !trailing)) {
			call.ret(0x80070057);
			return;
		}
		const int32_t total = entry->position.back();
		call.store<int32_t>(call[3], index < 0 ? entry->from_right ? total : 0 : index >= count ? entry->from_right ? 0 : total :
			entry->edge(size_t(index), trailing));
		call.ret(0);
	});
	registry.add("ScriptStringXtoCP", 4, [=](ApiCall &call) {
		const auto *entry = find_string(call[0]);
		if (!entry || !call[2] || !call[3]) {
			call.ret(0x80070057);
			return;
		}
		const int32_t x = call.i32(1), count = int32_t(entry->text.size());
		int32_t index = count, trailing = 0;
		if (entry->from_right ? x >= entry->position.back() : x < 0) {
			index = -1;
			trailing = 1;
		} else if (entry->ordered && x >= 0) {
			for (int32_t i = 0; i < count; ++i) {
				const auto at = size_t(i);
				if (x < entry->left[at] || x >= entry->left[at] + entry->width(at))
					continue;
				index = i;
				trailing = std::abs(x - entry->edge(at, false)) >= (entry->width(at) + 1) / 2;
				break;
			}
		} else if (x < entry->position.back() && !entry->from_right) {
			for (int32_t i = 0; i < count; ++i)
				if (x < entry->position[size_t(i) + 1]) {
					index = i;
					trailing = x - entry->position[size_t(i)] >= (entry->position[size_t(i) + 1] - entry->position[size_t(i)] + 1) / 2;
					break;
				}
		}
		call.store<int32_t>(call[2], index);
		call.store<int32_t>(call[3], trailing);
		call.ret(0);
	});
	// The item, shape and place calls of Uniscribe: runs of one script and direction, glyphs named by the face's own index, as
	// GetGlyphIndicesW gives it, and the advances the font gives. The script cache keeps the font a device context had, so the calls that receive no device context still know it, as on Windows.
	const auto cached_font = [=, this](ApiCall &call, uint64_t dc_handle, uint64_t cache) -> const DesktopFont * {
		if (const auto *dc = dc_handle ? objects.dc(dc_handle) : nullptr; dc && objects.font(dc->font)) {
			if (cache)
				call.store_pointer(cache, dc->font);
			return objects.font(dc->font);
		}
		return cache ? objects.font(call.load_pointer(cache)) : nullptr;
	};
	// The characters behind a glyph ScriptShape gave for a font, and whether the face lacks them: none for a glyph it never gave.
	const auto script_characters = [this](const DesktopFont &font, uint16_t glyph) -> std::pair<const std::u16string *, bool> {
		const auto table = script_glyphs.find(std::string(font.definition.begin(), font.definition.end()));
		if (table == script_glyphs.end())
			return {nullptr, false};
		if (table->second.base && glyph >= table->second.base) {
			const size_t index = glyph - table->second.base;
			return {index < table->second.missing.size() ? &table->second.missing[index] : nullptr, true};
		}
		const auto found = table->second.characters.find(glyph);
		return {found == table->second.characters.end() ? nullptr : &found->second, false};
	};
	// ScriptIsComplex(text, count, flags): whether a text needs more than its characters drawn one after the other. The flags take the
	// ASCII digits and the characters of no script for such ones too.
	registry.add("ScriptIsComplex", 3, [](ApiCall &call) {
		constexpr uint32_t complex_scripts = 1, digits = 2, neutral = 4, s_ok = 0, s_false = 1;
		const uint32_t flags = call.u32(2);
		uint32_t answer = s_false;
		for (int32_t index = 0; index < call.i32(1) && answer == s_false; ++index) {
			const auto character = call.load<char16_t>(call[0] + uint64_t(index) * 2);
			if (((flags & complex_scripts) && complex_character(character)) || ((flags & digits) && character >= u'0' && character <= u'9') ||
				((flags & neutral) && neutral_character(character)))
				answer = s_ok;
		}
		call.ret(answer);
	});
	// ScriptItemize(text, count, item capacity, control, state, SCRIPT_ITEM, item count): the runs and the end marker after them.
	const auto itemize = [=](ApiCall &call, uint64_t tags, uint64_t made) {
		const int32_t count = call.i32(1), capacity = call.i32(2);
		if (!call[0] || count <= 0 || count > 0x1000000 || !call[5] || capacity < 2) {
			call.ret(0x80070057U);
			return;
		}
		const auto bytes = call.read(call[0], size_t(count) * 2);
		std::u16string text(size_t(count), u'\0');
		std::memcpy(text.data(), bytes.data(), bytes.size());
		std::optional<TextItemSettings> settings;
		const uint32_t control = call[3] ? call.load<uint32_t>(call[3]) : 0;
		const uint16_t state = call[4] ? call.load<uint16_t>(call[4]) : 0;
		if (call[3] && call[4])
			settings = text_settings(control, state);
		const auto divided = divide_text(text, settings ? &*settings : nullptr);
		const auto &items = divided.items;
		if (items.size() + 1 > size_t(capacity)) {
			call.ret(0x8007000eU);
			return;
		}
		std::vector<uint8_t> runs;
		const auto put = [&runs](uint32_t value, size_t bytes) {
			for (size_t i = 0; i < bytes; ++i)
				runs.push_back(uint8_t(value >> (i * 8)));
		};
		for (size_t i = 0; i < items.size(); ++i) {
			const auto &item = items[i];
			ScriptAnalysis analysis;
			analysis.run = uint16_t(item.script | (item.right ? ScriptAnalysis::right : 0) | (item.layout_right ? ScriptAnalysis::layout_right : 0));
			if (divided.ordered && !i && (control & link_string_before))
				analysis.run |= ScriptAnalysis::link_before;
			if (divided.ordered && i + 1 == items.size() && (control & link_string_after))
				analysis.run |= ScriptAnalysis::link_after;
			const uint16_t kept = settings ? state & uint16_t(~(ScriptAnalysis::level | ScriptAnalysis::override_direction)) : 0;
			analysis.state = uint16_t(kept | (item.level & ScriptAnalysis::level) | (item.overridden ? ScriptAnalysis::override_direction : 0));
			put(uint32_t(item.first), 4);
			put(analysis.run, 2);
			put(analysis.state, 2);
			if (tags)
				call.store<uint32_t>(tags + i * 4, open_type_script(item.script));
		}
		put(uint32_t(count), 4);
		put(0, 4);
		call.write(call[5], runs);
		if (made)
			call.store<int32_t>(made, int32_t(items.size()));
		call.ret(0);
	};
	registry.add("ScriptItemize", 7, [=](ApiCall &call) { itemize(call, 0, call[6]); });
	// ScriptItemizeOpenType: the same runs, with the OpenType tag of each one's script in an array of its own.
	registry.add("ScriptItemizeOpenType", 8, [=](ApiCall &call) {
		if (!call[6] || !call[7]) {
			call.ret(0x80070057U);
			return;
		}
		itemize(call, call[6], call[7]);
	});
	// ScriptGetFontLanguageTags(dc, cache, analysis, script tag, capacity, tags, count): the default language.
	registry.add("ScriptGetFontLanguageTags", 7, [](ApiCall &call) {
		if (!call[5] || !call[6] || call.i32(4) < 1) {
			call.ret(0x80070057U);
			return;
		}
		call.store<uint32_t>(call[5], 0x746c6664);
		call.store<int32_t>(call[6], 1);
		call.ret(0);
	});
	// ScriptGetFontScriptTags(dc, cache, analysis, capacity, tags, count): the default script serves every font's text here.
	registry.add("ScriptGetFontScriptTags", 6, [](ApiCall &call) {
		if (!call[4] || !call[5] || call.i32(3) < 1) {
			call.ret(0x80070057U);
			return;
		}
		call.store<uint32_t>(call[4], 0x544c4644);
		call.store<int32_t>(call[5], 1);
		call.ret(0);
	});
	// No layout feature of the font is applied, so none is offered, and a glyph has no form but its own.
	registry.add("ScriptGetFontFeatureTags", 8, [](ApiCall &call) {
		if (!call[6] || !call[7] || call.i32(5) < 1) {
			call.ret(0x80070057U);
			return;
		}
		call.store<int32_t>(call[7], 0);
		call.ret(0);
	});
	registry.add("ScriptGetFontAlternateGlyphs", 10, [](ApiCall &call) {
		if (!call[8] || !call[9] || call.i32(7) < 1) {
			call.ret(0x80070057U);
			return;
		}
		call.store<uint16_t>(call[8], uint16_t(call.u32(6)));
		call.store<int32_t>(call[9], 1);
		call.ret(0);
	});
	registry.add("ScriptSubstituteSingleGlyph", 9, [](ApiCall &call) {
		if (!call[8]) {
			call.ret(0x80070057U);
			return;
		}
		call.store<uint16_t>(call[8], uint16_t(call.u32(7)));
		call.ret(0);
	});
	// ScriptShapeOpenType(dc, cache, analysis, script, language, range lengths, range properties, ranges, text, count, glyph capacity,
	// clusters, character properties, glyphs, glyph properties, glyph count): ScriptShape with four bytes of properties for each glyph.
	registry.add("ScriptShapeOpenType", 16, [&registry](ApiCall &call) {
		if (!call[12]) {
			call.ret(0x80070057U);
			return;
		}
		auto run = call.with({call[0], call[1], call[8], call[9], call[10], call[2], call[13], call[11], call[14], call[15]});
		registry.handler("ScriptShape")(run);
		if (!run.result) {
			const auto glyphs = size_t(call.load<int32_t>(call[15]));
			const auto attributes = call.read(call[14], glyphs * 2);
			std::vector<uint8_t> properties(glyphs * 4, 0);
			for (size_t i = 0; i < glyphs; ++i)
				std::copy_n(&attributes[i * 2], 2, &properties[i * 4]);
			call.write(call[14], properties);
			// Of plain text, Uniscribe names the blanks alone as characters to shape without their neighbours.
			for (size_t i = 0; i < size_t(call.i32(9)); ++i)
				call.store<uint16_t>(call[12] + i * 2, call.load<uint16_t>(call[8] + i * 2) == u' ');
		}
		call.ret(run.result);
	});
	// ScriptPlaceOpenType(dc, cache, analysis, script, language, range lengths, range properties, ranges, text, clusters, character
	// properties, count, glyphs, glyph properties, glyph count, advances, offsets, ABC).
	registry.add("ScriptPlaceOpenType", 18, [&registry](ApiCall &call) {
		auto run = call.with({call[0], call[1], call[12], call[14], call[13], call[2], call[15], call[16], call[17]});
		registry.handler("ScriptPlace")(run);
		call.ret(run.result);
	});
	// ScriptGetCMap(dc, cache, text, count, flags, glyphs): S_FALSE when the font lacks a character, whose glyph is then the missing one.
	registry.add("ScriptGetCMap", 6, [=, this](ApiCall &call) {
		const int32_t count = call.i32(3);
		if (!call[2] || !call[5] || count <= 0 || count > 0x100000) {
			call.ret(0x80070057U);
			return;
		}
		const auto *font = cached_font(call, call[0], call[1]);
		if (!font) {
			call.ret(0x8000000aU);
			return;
		}
		const auto text = call.read(call[2], size_t(count) * 2);
		std::vector<uint16_t> units(static_cast<size_t>(count));
		std::memcpy(units.data(), text.data(), text.size());
		const auto glyphs = objects.text().logical_glyph_ids(font->definition, units);
		for (size_t i = 0; i < glyphs.size(); ++i)
			call.store<uint16_t>(call[5] + i * 2, glyphs[i]);
		call.ret(std::find(glyphs.begin(), glyphs.end(), 0) == glyphs.end() ? 0 : 1);
	});
	registry.add("ScriptCacheGetHeight", 3, [=, this](ApiCall &call) {
		const auto *font = call[2] ? cached_font(call, call[0], call[1]) : nullptr;
		if (font)
			call.store<int32_t>(call[2], objects.text().logical_metrics(font->definition).height);
		call.ret(font ? 0 : call[2] ? 0x8000000aU : 0x80070057U);
	});
	registry.add("ScriptGetGlyphABCWidth", 4, [=, this](ApiCall &call) {
		const auto *font = call[3] ? cached_font(call, call[0], call[1]) : nullptr;
		if (font) {
			const auto box = objects.text().logical_glyph_box(font->definition, uint16_t(call.u32(2)));
			call.store<int32_t>(call[3], box.left);
			call.store<int32_t>(call[3] + 4, box.right - box.left);
			call.store<int32_t>(call[3] + 8, box.advance - box.right);
		}
		call.ret(font ? 0 : call[3] ? 0x8000000aU : 0x80070057U);
	});
	// ScriptJustify(visual attributes, advances, glyphs, difference, least kashida, justified advances): the blanks take the difference, or
	// every character when there are none, the last ones what does not divide. The end of the line gets no room after it.
	registry.add("ScriptJustify", 6, [](ApiCall &call) {
		const int32_t glyphs = call.i32(2), difference = call.i32(3);
		if (!call[0] || !call[1] || !call[5] || glyphs <= 0 || glyphs > 0x100000) {
			call.ret(0x80070057U);
			return;
		}
		const auto attributes = call.read(call[0], size_t(glyphs) * 2);
		const auto taking = [&](uint8_t kind) {
			std::vector<size_t> found;
			for (size_t i = 0; i < size_t(glyphs) - (difference > 0); ++i)
				if ((attributes[i * 2] & 15) == kind)
					found.push_back(i);
			return found;
		};
		std::vector<int32_t> widths(static_cast<size_t>(glyphs));
		for (size_t i = 0; i < widths.size(); ++i)
			widths[i] = call.load<int32_t>(call[1] + i * 4);
		constexpr uint8_t justify_character = 2, justify_blank = 4;
		auto places = taking(justify_blank);
		if (places.empty())
			places = taking(justify_character);
		int32_t rest = difference;
		for (size_t i = 0; i < places.size(); ++i) {
			const int32_t left = int32_t(places.size() - i), share = rest / left;
			const int32_t width = std::max(0, widths[places[i]] + share);
			rest -= width - widths[places[i]];
			widths[places[i]] = width;
		}
		for (size_t i = 0; i < widths.size(); ++i)
			call.store<int32_t>(call[5] + i * 4, widths[i]);
		call.ret(0);
	});
	// ScriptApplyLogicalWidth(character widths, characters, glyphs, clusters, visual attributes, advances, analysis, ABC, justified
	// advances): the glyphs of a cluster get the width of its characters, each an even part of what is missing.
	registry.add("ScriptApplyLogicalWidth", 9, [load_analysis](ApiCall &call) {
		const int32_t characters = call.i32(1), glyphs = call.i32(2);
		if (!call[0] || !call[3] || !call[5] || !call[8] || characters <= 0 || glyphs <= 0 || characters > 0x100000 || glyphs > 0x100000) {
			call.ret(0x80070057U);
			return;
		}
		std::vector<int32_t> widths(static_cast<size_t>(glyphs));
		for (size_t i = 0; i < widths.size(); ++i)
			widths[i] = call.load<int32_t>(call[5] + i * 4);
		const bool reversed = load_analysis(call, call[6]).reversed();
		for (int32_t first = 0; first < characters;) {
			const auto glyph = call.load<uint16_t>(call[3] + uint64_t(first) * 2);
			int32_t last = first, wanted = 0;
			for (; last < characters && call.load<uint16_t>(call[3] + uint64_t(last) * 2) == glyph; ++last)
				wanted += call.load<int32_t>(call[0] + uint64_t(last) * 4);
			// The glyphs of a cluster go up to the next one, which stands to the left where the text runs from the right.
			int32_t begin = glyph, end = last < characters ? call.load<uint16_t>(call[3] + uint64_t(last) * 2) : glyphs;
			if (reversed) {
				begin = last < characters ? end + 1 : 0;
				end = glyph + 1;
			}
			first = last;
			if (begin >= end || end > glyphs)
				continue;
			int32_t rest = wanted;
			for (int32_t i = begin; i < end; ++i)
				rest -= widths[size_t(i)];
			for (int32_t i = begin; i < end; ++i) {
				const int32_t share = i + 1 == end ? rest : rest / (end - i);
				widths[size_t(i)] += share;
				rest -= share;
			}
		}
		for (size_t i = 0; i < widths.size(); ++i)
			call.store<int32_t>(call[8] + i * 4, widths[i]);
		if (call[7])
			call.store<int32_t>(call[7] + 4, std::accumulate(widths.begin(), widths.end(), 0) - call.load<int32_t>(call[7]) - call.load<int32_t>(call[7] + 8));
		call.ret(0);
	});
	// ScriptShape(dc, cache, text, count, glyph capacity, analysis, glyphs, clusters, visual attributes, glyph count).
	registry.add("ScriptShape", 10, [=, this](ApiCall &call) {
		const int32_t count = call.i32(3), capacity = call.i32(4);
		if (!call[2] || count <= 0 || !call[6] || !call[7] || !call[8] || !call[9]) {
			call.ret(0x80070057U);
			return;
		}
		const auto *shaped = cached_font(call, call[0], call[1]);
		if (!shaped) {
			call.ret(0x8000000aU);
			return;
		}
		const auto text = call.read(call[2], size_t(count) * 2);
		std::vector<uint16_t> units(static_cast<size_t>(count));
		std::memcpy(units.data(), text.data(), text.size());
		auto &table = script_glyphs[std::string(shaped->definition.begin(), shaped->definition.end())];
		table.base = objects.text().logical_glyph_count(shaped->definition);
		const auto analysis = load_analysis(call, call[5]);
		const auto drawn = shape_text({reinterpret_cast<const char16_t *>(units.data()), units.size()}, analysis.item(),
			!(analysis.state & ScriptAnalysis::no_swapping), has_character(shaped->definition));
		std::vector<uint16_t> glyphs;
		std::vector<uint8_t> clusters(size_t(count) * 2), attributes;
		for (size_t index = 0; index < drawn.size(); ++index) {
			const auto &character = drawn[index].shown;
			uint16_t glyph = objects.text().logical_glyph_ids(shaped->definition, to_units(character)).front();
			if (!glyph && character[0]) {
				// A character the face lacks keeps its own identifier past the face's glyphs, while those last.
				auto found = std::find(table.missing.begin(), table.missing.end(), character);
				if (found == table.missing.end() && table.missing.size() < 4096) {
					table.missing.push_back(character);
					found = table.missing.end() - 1;
				}
				const uint64_t named = uint64_t(table.base) + uint64_t(found - table.missing.begin());
				if (found != table.missing.end() && named < 0xffff)
					glyph = uint16_t(named);
			} else if (glyph) {
				table.characters.emplace(glyph, character);
			}
			const auto at = uint16_t(analysis.reversed() ? drawn.size() - 1 - index : index);
			for (size_t unit = drawn[index].first; drawn[index].starts && unit < drawn[index].first + drawn[index].count; ++unit) {
				clusters[unit * 2] = uint8_t(at);
				clusters[unit * 2 + 1] = uint8_t(at >> 8);
			}
			glyphs.push_back(glyph);
			// SCRIPT_VISATTR: how it stretches, whether it starts its cluster, a mark over a letter, and one without a width.
			attributes.push_back(uint8_t(drawn[index].justification | (drawn[index].starts ? 0x10 : 0) | (drawn[index].mark ? 0x20 : 0) |
				(drawn[index].mark || drawn[index].hidden ? 0x40 : 0)));
		}
		if (analysis.reversed()) {
			std::reverse(glyphs.begin(), glyphs.end());
			std::reverse(attributes.begin(), attributes.end());
		}
		for (size_t i = attributes.size(); i-- > 0;)
			attributes.insert(attributes.begin() + ptrdiff_t(i) + 1, 0);
		if (size_t(capacity) < glyphs.size()) {
			call.ret(0x8007000eU);
			return;
		}
		std::vector<uint8_t> glyph_bytes(glyphs.size() * 2);
		std::memcpy(glyph_bytes.data(), glyphs.data(), glyph_bytes.size());
		call.write(call[6], glyph_bytes);
		call.write(call[7], clusters);
		call.write(call[8], attributes);
		call.store<int32_t>(call[9], int32_t(glyphs.size()));
		call.ret(0);
	});
	// ScriptPlace(dc, cache, glyphs, count, visual attributes, analysis, advances, offsets, ABC).
	registry.add("ScriptPlace", 9, [=, this](ApiCall &call) {
		const int32_t count = call.i32(3);
		const auto *font = cached_font(call, call[0], call[1]);
		if (!call[2] || count <= 0 || !call[6]) {
			call.ret(0x80070057U);
			return;
		}
		if (!font) {
			call.ret(0x8000000aU);
			return;
		}
		const auto bytes = call.read(call[2], size_t(count) * 2);
		std::vector<uint16_t> glyphs(static_cast<size_t>(count));
		std::memcpy(glyphs.data(), bytes.data(), bytes.size());
		auto advances = objects.text().logical_glyph_advances(font->definition, glyphs);
		for (size_t index = 0; index < glyphs.size(); ++index)
			if (const auto [characters, missing] = script_characters(*font, glyphs[index]); missing && characters) {
				const auto cumulative = measured_advances(font->definition, to_units(*characters));
				advances[index] = cumulative.empty() ? 0 : cumulative.back();
			}
		const auto attributes = call[4] ? call.read(call[4], size_t(count) * 2) : std::vector<uint8_t>(size_t(count) * 2, 0x10);
		constexpr uint8_t starts = 0x10, diacritic = 0x20, zero_width = 0x40;
		for (size_t index = 0; index < glyphs.size(); ++index)
			if (attributes[index * 2] & zero_width)
				advances[index] = 0;
		// A mark goes over the middle of its letter: the one before it, or after it where the text runs from the right.
		std::vector<uint8_t> offsets(size_t(count) * 8, 0);
		const bool reversed = load_analysis(call, call[5]).reversed();
		const uint32_t face_glyphs = objects.text().logical_glyph_count(font->definition);
		for (size_t index = 0; index < glyphs.size(); ++index) {
			if (!(attributes[index * 2] & diacritic) || glyphs[index] >= face_glyphs)
				continue;
			size_t base = index;
			while (!(attributes[base * 2] & starts) && (reversed ? base + 1 < glyphs.size() : base > 0))
				reversed ? ++base : --base;
			const auto box = objects.text().logical_glyph_box(font->definition, glyphs[index]);
			const int32_t shift = (advances[base] - box.left - box.right) / 2 - (reversed ? 0 : advances[base]);
			std::memcpy(&offsets[index * 8], &shift, 4);
		}
		int64_t total = 0;
		for (int32_t index = 0; index < count; ++index) {
			call.store<int32_t>(call[6] + uint64_t(index) * 4, advances[size_t(index)]);
			total += advances[size_t(index)];
		}
		if (call[7])
			call.write(call[7], offsets);
		if (call[8]) {
			call.store<int32_t>(call[8], 0);
			call.store<uint32_t>(call[8] + 4, uint32_t(total));
			call.store<int32_t>(call[8] + 8, 0);
		}
		call.ret(0);
	});
	// ScriptGetLogicalWidths(analysis, characters, glyphs, glyph advances, clusters, visual attributes, character widths): each run of
	// characters that names the same first glyph is one cluster, and the advances of its glyphs, up to the next cluster's first glyph, are
	// shared out evenly among its characters, the last taking what does not divide.
	registry.add("ScriptGetLogicalWidths", 7, [load_analysis](ApiCall &call) {
		const int32_t characters = call.i32(1), glyphs = call.i32(2);
		if (characters <= 0 || glyphs <= 0 || !call[3] || !call[4] || !call[6] || characters > 0x100000 || glyphs > 0x100000)
			return call.ret(uint32_t(0x80070057));
		std::vector<int32_t> advance(size_t(glyphs), 0);
		std::vector<uint16_t> cluster(size_t(characters), 0);
		for (int32_t index = 0; index < glyphs; ++index)
			advance[size_t(index)] = call.load<int32_t>(call[3] + uint64_t(index) * 4);
		for (int32_t index = 0; index < characters; ++index)
			cluster[size_t(index)] = call.load<uint16_t>(call[4] + uint64_t(index) * 2);
		const bool reversed = load_analysis(call, call[0]).reversed();
		for (int32_t first = 0; first < characters;) {
			int32_t last = first + 1;
			while (last < characters && cluster[size_t(last)] == cluster[size_t(first)])
				++last;
			const auto [start, stop] = cluster_glyphs(cluster, size_t(first), size_t(last), glyphs, reversed);
			int32_t width = 0;
			for (int32_t glyph = start; glyph < stop; ++glyph)
				width += advance[size_t(glyph)];
			const int32_t count = last - first, share = width / count;
			for (int32_t index = first; index < last; ++index)
				call.store<int32_t>(call[6] + uint64_t(index) * 4, index + 1 == last ? width - share * (count - 1) : share);
			first = last;
		}
		call.ret(0);
	});
	// ScriptTextOut(dc, cache, x, y, options, rect, analysis, reserved, reserved, glyphs, count, advances, justified advances, offsets).
	registry.add("ScriptTextOut", 14, [=, this](ApiCall &call) {
		auto *dc = objects.dc(call[0]);
		const int32_t count = call.i32(10);
		if (!dc || !objects.font(dc->font) || !call[9] || count <= 0 || !call[11]) {
			call.ret(0x80070057U);
			return;
		}
		const auto bytes = call.read(call[9], size_t(count) * 2);
		std::u16string text(size_t(count), u'\0');
		std::memcpy(text.data(), bytes.data(), bytes.size());
		std::vector<int32_t> deltas(static_cast<size_t>(count)), shifts(static_cast<size_t>(count));
		for (int32_t index = 0; index < count; ++index) {
			deltas[size_t(index)] = call.load<int32_t>((call[12] ? call[12] : call[11]) + uint64_t(index) * 4);
			// GOFFSET: how far a glyph is drawn from its place; the way up is left out.
			shifts[size_t(index)] = call[13] ? call.load<int32_t>(call[13] + uint64_t(index) * 8) : 0;
		}
		const auto analysis = load_analysis(call, call[6]);
		if ((analysis.run & ScriptAnalysis::right) && !analysis.reversed()) {
			std::reverse(text.begin(), text.end());
			std::reverse(deltas.begin(), deltas.end());
			std::reverse(shifts.begin(), shifts.end());
		}
		std::optional<DesktopRect> rect;
		if (call[5])
			rect = DesktopRect{call.load<int32_t>(call[5]), call.load<int32_t>(call[5] + 4), call.load<int32_t>(call[5] + 8), call.load<int32_t>(call[5] + 12)};
		// A run with characters the face lacks is drawn by character, as text output draws it, when every glyph's characters are known;
		// each glyph's advance goes to its first unit.
		const auto &font = *objects.font(dc->font);
		bool lacking = false, known = true;
		std::u16string characters;
		std::vector<int32_t> character_deltas, character_shifts;
		for (int32_t index = 0; index < count && known; ++index) {
			const auto [glyph_characters, missing] = script_characters(font, uint16_t(text[size_t(index)]));
			lacking = lacking || missing;
			known = glyph_characters != nullptr;
			if (!known)
				break;
			characters += *glyph_characters;
			character_deltas.push_back(deltas[size_t(index)]);
			character_deltas.resize(characters.size(), 0);
			character_shifts.resize(characters.size(), shifts[size_t(index)]);
		}
		if (lacking && known)
			draw_run(*dc, call.i32(2), call.i32(3), call.u32(4) & 6, rect ? &*rect : nullptr, characters, character_deltas, false, true, character_shifts);
		else
			draw_run(*dc, call.i32(2), call.i32(3), call.u32(4) & 6, rect ? &*rect : nullptr, text, deltas, true, true, shifts);
		call.ret(0);
	});
	// The characters of a cluster share its width evenly, but where the script has marks the caret only stops at whole clusters.
	const auto character_places = [load_analysis](const ApiCall &call, int32_t count, int32_t glyphs, uint64_t clusters, uint64_t advances, uint64_t analysis) {
		std::vector<uint16_t> names(static_cast<size_t>(count));
		for (size_t i = 0; i < names.size(); ++i)
			names[i] = clusters ? call.load<uint16_t>(clusters + i * 2) : uint16_t(i);
		const auto run = load_analysis(call, analysis);
		const bool whole = run.script() < text_scripts().size() && (text_scripts()[run.script()].flags & TextScript::needs_caret);
		CharacterPlaces made;
		int32_t x = 0;
		for (size_t first = 0; first < names.size();) {
			size_t last = first + 1;
			while (last < names.size() && names[last] == names[first])
				++last;
			const auto [start, stop] = cluster_glyphs(names, first, last, glyphs, run.reversed());
			int32_t width = 0;
			for (int32_t glyph = start; glyph < stop; ++glyph)
				width += call.load<int32_t>(advances + uint64_t(glyph) * 4);
			const auto length = int32_t(last - first);
			for (int32_t i = 0; i < length; ++i) {
				// The parts are even from the left, whichever side the text runs from.
				const int32_t part = whole ? 0 : run.reversed() ? width - width * (length - i) / length : width * i / length;
				made.places.push_back(x + part);
				made.clusters.push_back(whole ? first : first + size_t(i));
			}
			x += width;
			first = last;
		}
		made.places.push_back(x);
		made.clusters.push_back(names.size());
		return made;
	};
	// ScriptCPtoX(position, trailing, characters, glyphs, clusters, visual attributes, advances, analysis, x).
	registry.add("ScriptCPtoX", 9, [=](ApiCall &call) {
		const int32_t position = call.i32(0), count = call.i32(2);
		if (!call[6] || !call[8] || count < 0 || count > 0x100000) {
			call.ret(0x80070057U);
			return;
		}
		const auto made = character_places(call, count, call[4] ? std::max(0, call.i32(3)) : count, call[4], call[6], call[7]);
		int32_t x = position < 0 ? 0 : made.places[size_t(std::min(position, count))];
		if (call.u32(1) && position >= 0 && position < count) {
			auto next = size_t(position) + 1;
			while (next < size_t(count) && made.clusters[next] == made.clusters[size_t(position)])
				++next;
			x = made.places[next];
		}
		call.store<int32_t>(call[8], load_analysis(call, call[7]).reversed() ? made.places.back() - x : x);
		call.ret(0);
	});
	// ScriptXtoCP(x, characters, glyphs, clusters, visual attributes, advances, analysis, position, trailing).
	registry.add("ScriptXtoCP", 9, [=](ApiCall &call) {
		const int32_t count = call.i32(1);
		if (!call[5] || !call[7] || !call[8] || count < 0 || count > 0x100000) {
			call.ret(0x80070057U);
			return;
		}
		const auto made = character_places(call, count, call[3] ? std::max(0, call.i32(2)) : count, call[3], call[5], call[6]);
		const int32_t x = load_analysis(call, call[6]).reversed() ? made.places.back() - call.i32(0) : call.i32(0);
		int32_t position = count, trailing = 0;
		if (x < 0) {
			position = -1;
			trailing = 1;
		} else {
			for (size_t first = 0; first < size_t(count);) {
				size_t next = first + 1;
				while (next < size_t(count) && made.clusters[next] == made.clusters[first])
					++next;
				if (x < made.places[next]) {
					// The far half of a character gives the number of characters to go past it.
					position = int32_t(first);
					trailing = x - made.places[first] >= (made.places[next] - made.places[first] + 1) / 2 ? int32_t(next - first) : 0;
					break;
				}
				first = next;
			}
		}
		call.store<int32_t>(call[7], position);
		call.store<int32_t>(call[8], trailing);
		call.ret(0);
	});
	// ScriptLayout(runs, levels, visual to logical, logical to visual).
	registry.add("ScriptLayout", 4, [](ApiCall &call) {
		const int32_t runs = call.i32(0);
		if (runs <= 0 || runs > 0x100000 || !call[1] || (!call[2] && !call[3])) {
			call.ret(0x80070057U);
			return;
		}
		auto levels = call.read(call[1], size_t(runs));
		for (auto &level : levels)
			level &= 63;
		const auto order = visual_order(levels);
		for (size_t index = 0; index < order.size(); ++index) {
			if (call[2])
				call.store<int32_t>(call[2] + index * 4, order[index]);
			if (call[3])
				call.store<int32_t>(call[3] + uint64_t(order[index]) * 4, int32_t(index));
		}
		call.ret(0);
	});
	registry.add("ScriptFreeCache", 1, [](ApiCall &call) {
		if (call[0])
			call.store_pointer(call[0], 0);
		call.ret(0);
	});
	registry.add("ScriptStringOut", 8, [=, this](ApiCall &call) {
		const auto *entry = find_string(call[0]);
		auto *dc = entry ? objects.dc(entry->dc) : nullptr;
		if (!dc || !objects.font(dc->font)) {
			call.ret(0x80070057);
			return;
		}
		const DeviceMap map(*dc);
		const uint32_t options = call.u32(3);
		std::optional<DesktopRect> rect;
		if (call[4])
			rect = DesktopRect{call.load<int32_t>(call[4]), call.load<int32_t>(call[4] + 4), call.load<int32_t>(call[4] + 8), call.load<int32_t>(call[4] + 12)};
		if (rect)
			rect = map.box(*rect);
		const int32_t count = int32_t(entry->text.size());
		const int32_t low = std::clamp(call.i32(5), 0, count), high = std::clamp(call.i32(6), 0, count);
		const bool disabled = call.u32(7) != 0;
		const auto saved_text = dc->text_color, saved_background = dc->background_color, saved_mode = dc->background_mode;
		const auto saved_align = dc->text_align;
		dc->text_align &= ~uint32_t(1 | 2 | 4 | 24);
		if (disabled)
			dc->text_color = objects.system_color(17);
		const auto segment = [&](int32_t from, int32_t to, bool selected) {
			if (from >= to)
				return;
			if (selected && !disabled) {
				dc->background_color = objects.system_color(13);
				dc->text_color = objects.system_color(14);
				dc->background_mode = 2;
			}
			const auto [x, y] = map.point(double(call.i32(1)) + entry->position[size_t(from)], call.i32(2));
			draw_run(*dc, x, y, options, rect ? &*rect : nullptr, std::u16string_view(entry->text).substr(size_t(from), size_t(to - from)), {});
			dc->text_color = disabled ? objects.system_color(17) : saved_text;
			dc->background_color = saved_background;
			dc->background_mode = saved_mode;
		};
		if (entry->ordered) {
			// The whole line is drawn, and the marked characters again in their colours, wherever they stand.
			const uint32_t reading = entry->from_right ? 0x80 : 0;
			std::vector<int32_t> widths(size_t(count), 0);
			for (int32_t i = 0; i < count; ++i)
				widths[size_t(i)] = entry->width(size_t(i));
			const auto draw = [&](const DesktopRect *box, uint32_t how) {
				const auto [x, y] = map.point(call.i32(1), call.i32(2));
				draw_run(*dc, x, y, how | reading, box, entry->text, widths);
			};
			draw(rect ? &*rect : nullptr, options);
			const auto height = call.load<int32_t>(entry->block + 4);
			for (int32_t i = low; i < high; ++i) {
				const auto at = size_t(i);
				DesktopRect cell = map.box({call.i32(1) + entry->left[at], call.i32(2), call.i32(1) + entry->left[at] + entry->width(at), call.i32(2) + height});
				if (rect && (options & 4))
					cell = {std::max(cell.left, rect->left), std::max(cell.top, rect->top), std::min(cell.right, rect->right), std::min(cell.bottom, rect->bottom)};
				if (cell.left >= cell.right || cell.top >= cell.bottom)
					continue;
				dc->background_color = objects.system_color(13);
				dc->text_color = objects.system_color(14);
				dc->background_mode = 2;
				draw(&cell, 4);
			}
			dc->background_color = saved_background;
			dc->background_mode = saved_mode;
		} else if (low < high) {
			segment(0, low, false);
			segment(low, high, true);
			segment(high, count, false);
		} else {
			segment(0, count, false);
		}
		dc->text_color = saved_text;
		dc->text_align = saved_align;
		call.ret(0);
	});
	// ScriptGetProperties(table, count): what Uniscribe knows of each script. The table stays for the life of the process, as Uniscribe's does.
	auto script_table = std::make_shared<uint64_t>(0);
	// SCRIPT_FONTPROPERTIES(dc, cache, properties): the face's glyph for a space as the blank, its missing glyph 0 as the default and the
	// invalid glyph, and no kashida.
	registry.add("ScriptGetFontProperties", 3, [=, this](ApiCall &call) {
		if (!call[2] || call.load<int32_t>(call[2]) != 16) {
			call.ret(0x80070057U);
			return;
		}
		const auto *font = cached_font(call, call[0], call[1]);
		if (!font) {
			call.ret(0x8000000aU);
			return;
		}
		const uint16_t space = u' ';
		const auto blank = objects.text().logical_glyph_ids(font->definition, std::span<const uint16_t>(&space, 1));
		call.store<uint16_t>(call[2] + 4, blank.empty() ? 0 : blank[0]);
		call.store<uint16_t>(call[2] + 6, 0);
		call.store<uint16_t>(call[2] + 8, 0);
		call.store<uint16_t>(call[2] + 10, 0xffff);
		call.store<int32_t>(call[2] + 12, 0);
		call.ret(0);
	});
	// SCRIPT_DIGITSUBSTITUTE of a locale: the languages of its national and traditional digits, and which the user wants.
	struct DigitSubstitute {
		enum : uint8_t { context, none, national, traditional };
		uint16_t national_language = 9, traditional_language = 9;
		uint8_t wanted = none;
	};
	const auto locale_digits = [](uint32_t id) {
		const auto known = find_locale(id);
		const auto locale = known && known->id != 0x7f ? *known : *find_locale(0x409);
		DigitSubstitute digits;
		digits.traditional_language = locale.id & 0x3ff;
		if (has_digits(digits.traditional_language))
			digits.national_language = digits.traditional_language;
		// LOCALE_IDIGITSUBSTITUTION.
		if (const auto wanted = locale_text(locale, 0x1014); wanted && !wanted->empty())
			digits.wanted = uint8_t(wanted->front() - u'0');
		return digits;
	};
	// ScriptApplyDigitSubstitution(digits, control, state): the user's own digits when none are given.
	registry.add("ScriptApplyDigitSubstitution", 3, [locale_digits](ApiCall &call) {
		if (!call[1] || !call[2]) {
			call.ret(0x80070057U);
			return;
		}
		auto digits = locale_digits(0x400);
		if (call[0]) {
			const uint32_t languages = call.load<uint32_t>(call[0]);
			digits = {uint16_t(languages), uint16_t(languages >> 16), call.load<uint8_t>(call[0] + 4)};
		}
		if (digits.wanted > DigitSubstitute::traditional) {
			call.ret(0x80070057U);
			return;
		}
		uint32_t control = call.load<uint32_t>(call[1]) & ~uint32_t(0xffff | context_digits);
		uint16_t state = call.load<uint16_t>(call[2]) & uint16_t(~ScriptAnalysis::substitutes_digits);
		switch (digits.wanted) {
		case DigitSubstitute::context: control |= digits.traditional_language | context_digits; break;
		case DigitSubstitute::traditional: control |= digits.traditional_language; break;
		case DigitSubstitute::national: control |= digits.national_language; break;
		default: control |= digits.national_language; break;
		}
		if (digits.wanted != DigitSubstitute::none)
			state |= ScriptAnalysis::substitutes_digits;
		call.store<uint32_t>(call[1], control);
		call.store<uint16_t>(call[2], state);
		call.ret(0);
	});
	registry.add("ScriptGetProperties", 2, [=, this](ApiCall &call) {
		if (!call[0] && !call[1]) {
			call.ret(0x80070057U);
			return;
		}
		if (!*script_table) {
			const auto block = process.map_memory(4096, PROT_READ | PROT_WRITE);
			if (!block) {
				call.ret(0x8007000eU);
				return;
			}
			// The array of pointers, then the eight bytes of SCRIPT_PROPERTIES each names.
			const uint64_t properties = block + text_scripts().size() * 8;
			for (size_t i = 0; i < text_scripts().size(); ++i) {
				const auto &script = text_scripts()[i];
				const uint32_t flags = script.flags;
				const auto moved = [flags](uint32_t first, uint32_t count, uint32_t to) { return (flags >> first & ((1U << count) - 1)) << to; };
				call.store<uint32_t>(properties + i * 8, script.language | moved(0, 4, 16) | uint32_t(script.charset) << 20 | moved(4, 4, 28));
				call.store<uint32_t>(properties + i * 8 + 4, moved(8, 5, 0));
				if (call.pointer_width() == 8)
					call.store<uint64_t>(block + i * 8, properties + i * 8);
				else
					call.store<uint32_t>(block + i * 4, uint32_t(properties + i * 8));
			}
			*script_table = block;
		}
		if (call[0])
			call.store_pointer(call[0], *script_table);
		if (call[1])
			call.store<int32_t>(call[1], int32_t(text_scripts().size()));
		call.ret(0);
	});
	registry.add("ScriptRecordDigitSubstitution", 2, [locale_digits](ApiCall &call) {
		if (!call[1]) {
			call.ret(0x80070057U);
			return;
		}
		const auto digits = locale_digits(call.u32(0));
		call.store<uint32_t>(call[1], uint32_t(digits.national_language) | uint32_t(digits.traditional_language) << 16);
		call.store<uint32_t>(call[1] + 4, digits.wanted);
		call.store<uint32_t>(call[1] + 8, 0);
		call.ret(0);
	});
	// ScriptBreak(text, count, analysis, breaks).
	registry.add("ScriptBreak", 4, [load_analysis](ApiCall &call) {
		const int32_t length = call.i32(1);
		if (!call[0] || !call[2] || !call[3] || length < 0 || length > 65536) {
			call.ret(0x80070057);
			return;
		}
		if (!length) {
			call.ret(0x80004005);
			return;
		}
		call.write(call[3], text_breaks(widen(call, call[0], length, false), load_analysis(call, call[2]).script()));
		call.ret(0);
	});
}

}

#else

namespace raven {

void NativeDesktop::register_text_api(ApiRegistry &)
{
}

}

#endif
