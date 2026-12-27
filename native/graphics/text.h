#pragma once

#include "font_library.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace raven {

struct TextMetrics {
	int32_t height,ascent,descent,internal_leading,external_leading,average_width,maximum_width;
	uint16_t first,last,default_character,break_character;
	uint8_t pitch;
};

struct TextExtent {
	int32_t width,height;
};

// Immutable typefaces and transient glyph masks; no Windows resource identities.
class TextRenderer {
public:
	explicit TextRenderer(const std::string &directory,FontLibrary fonts={});
	~TextRenderer();
	TextRenderer(const TextRenderer &) = delete;
	TextRenderer &operator=(const TextRenderer &) = delete;
	TextMetrics metrics(std::span<const uint8_t,92> definition);
	TextExtent extent(std::span<const uint8_t,92> definition,std::span<const uint16_t> text);
	std::vector<int32_t> advances(std::span<const uint8_t,92> definition,std::span<const uint16_t> text);
	std::vector<uint8_t> mask(std::span<const uint8_t,92> definition,std::span<const uint16_t> text,
		uint32_t width,uint32_t height,int32_t x,int32_t y,std::span<const std::array<int32_t,2>> positions={});
	// The same text, placed as the mask places it, as anti-aliased coverage (0..255): the frame and menus draw their text with it.
	std::vector<uint8_t> smooth(std::span<const uint8_t,92> definition,std::span<const uint16_t> text,
		uint32_t width,uint32_t height,int32_t x,int32_t y);

	// Windows-shaped services for any logical font and any text: unknown faces fall back to the closest bundled family,
	// missing glyphs draw the face's replacement glyph, and rendering returns anti-aliased coverage.
	TextMetrics logical_metrics(std::span<const uint8_t,92> definition);
	// One table of the face a logical font uses, as GetFontData hands it out (tag in the file's byte order, 'OS/2' is 0x4f532f32);
	// empty when the face has no such table.
	std::vector<uint8_t> logical_table(std::span<const uint8_t,92> definition,uint32_t tag);
	// The whole font file of that face, as GetFontData hands it out for table 0, or for 'ttcf' when the file is a TrueType collection
	// (collection is then set); empty when the face has no file to give.
	std::vector<uint8_t> logical_file(std::span<const uint8_t,92> definition,bool &collection);
	// The pairs of characters the face's kern table moves closer or apart, and by how many pixels at the size of the font.
	struct KerningPair {
		uint16_t first,second;
		int32_t amount;
	};
	// The characters of the first plane the face has a glyph for, in order, each with its glyph.
	std::vector<std::pair<uint16_t,uint16_t>> logical_characters(std::span<const uint8_t,92> definition);
	std::vector<KerningPair> logical_kerning(std::span<const uint8_t,92> definition);
	// That face as a number, the same for every logical font it stands for, and whether it is thickened or slanted for this one; 0 for the
	// symbol face, which has no file.
	struct FaceUse {
		uint32_t face=0;
		bool embolden=false,slant=false;
	};
	FaceUse logical_face(std::span<const uint8_t,92> definition);
	// What a face with such a number was loaded from: a host file, or the bytes a program handed over.
	std::optional<FontSource> face_source(uint32_t face) const;
	// The design units per em of that face, from its head table; 0 for the symbol face that has none.
	uint32_t logical_units_per_em(std::span<const uint8_t,92> definition);
	// Cumulative pixel advance after each UTF-16 unit; control characters advance by zero.
	std::vector<int32_t> logical_advances(std::span<const uint8_t,92> definition,std::span<const uint16_t> text);
	// Alpha coverage (0..255) of a box [x,x+width) x [y,y+height) in which text starts at left=origin_x, top=origin_y;
	// offsets, when given, are the x position of each unit relative to origin_x.
	std::vector<uint8_t> render(std::span<const uint8_t,92> definition,std::span<const uint16_t> text,
		uint32_t width,uint32_t height,int32_t origin_x,int32_t origin_y,std::span<const int32_t> offsets={});

	// Glyph identifiers: the indices of the face a logical font uses, as its cmap table maps characters to them and as programs that
	// read that table themselves compute. A character the face lacks maps to 0, its missing glyph.
	std::vector<uint16_t> logical_glyph_ids(std::span<const uint8_t,92> definition,std::span<const uint16_t> text);
	// How many glyphs the face has: identifiers from there up name none of its own.
	uint32_t logical_glyph_count(std::span<const uint8_t,92> definition);
	// The pixel advance of each glyph, not cumulative.
	std::vector<int32_t> logical_glyph_advances(std::span<const uint8_t,92> definition,std::span<const uint16_t> glyphs);
	// One glyph's black box in whole pixels around its origin on the baseline (y grows downward) and its advance, from the outline's
	// bounds, so any size measures; and its coverage over exactly that box.
	struct GlyphBox {
		int32_t left,top,right,bottom,advance;
	};
	GlyphBox logical_glyph_box(std::span<const uint8_t,92> definition,uint16_t glyph);
	std::vector<uint8_t> render_glyph_box(std::span<const uint8_t,92> definition,uint16_t glyph,const GlyphBox &box);
	// One glyph as lines and curves after a transform, y growing upward from the baseline. The parts of a contour begin where the one
	// before ends; between two control points of a run of quadratic curves lies a point halfway that is not written.
	struct GlyphOutline {
		enum Kind : uint16_t { lines=1,quadratic=2,cubic=3 };
		struct Point {
			float x,y;
		};
		struct Part {
			Kind kind;
			std::vector<Point> points;
		};
		struct Contour {
			Point start;
			std::vector<Part> parts;
		};
		std::vector<Contour> contours;
		// The box is that of the transformed glyph, and the advance goes along both axes.
		GlyphBox box;
		Point advance;
		std::vector<uint8_t> coverage;
	};
	// The matrix maps x to m[0]x+m[2]y and y to m[1]x+m[3]y. The glyph is one of the face's own, or that of a character, which a fallback
	// face gives where the font lacks it. Curves are all cubic when asked; the coverage of the box is drawn when asked. None for a font
	// without outlines.
	std::optional<GlyphOutline> glyph_outline(std::span<const uint8_t,92> definition,uint16_t value,bool is_glyph,std::span<const float,4> matrix,
		bool all_cubic,bool covered);
	// Alpha coverage of glyphs drawn as render() draws text, each at the next rounded advance or at its offset.
	std::vector<uint8_t> render_glyphs(std::span<const uint8_t,92> definition,std::span<const uint16_t> glyphs,
		uint32_t width,uint32_t height,int32_t origin_x,int32_t origin_y,std::span<const int32_t> offsets={});

	// Text or glyphs as GDI draws them, in the measured way where the font and the text allow it and as render() does otherwise: the
	// coverage of the box, and the part of it that has any ink, empty when none has. The runs drawn last are kept, as programs draw the
	// same words over and over.
	struct Run {
		std::vector<uint8_t> coverage;
		uint32_t left=0,top=0,right=0,bottom=0;
	};
	std::shared_ptr<const Run> run(std::span<const uint8_t,92> definition,std::span<const uint16_t> text,bool are_glyphs,
		uint32_t width,uint32_t height,int32_t origin_x,int32_t origin_y,std::span<const int32_t> offsets);
	// Cumulative advances, measured in the same way.
	std::vector<int32_t> text_advances(std::span<const uint8_t,92> definition,std::span<const uint16_t> text);

private:
	struct State;
	std::unique_ptr<State> state;
};

}
