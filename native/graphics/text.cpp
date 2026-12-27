#include "text.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkData.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMetrics.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkTypeface.h"
#include "include/core/SkStream.h"
#include "include/ports/SkFontMgr_empty.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <string>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <initializer_list>
#include <stdexcept>

namespace raven {

static uint32_t field(std::span<const uint8_t> bytes,size_t at,size_t count=4)
{
	uint32_t value=0;
	for (size_t i=0;i<count;++i) value|=uint32_t(bytes[at+i])<<(i*8);
	return value;
}

struct TextRenderer::State {
	std::array<sk_sp<SkTypeface>,3> faces;
	// Every bundled style: family (sans, mono, serif, then the dialog face) by regular, bold, italic, bold italic.
	std::array<std::array<sk_sp<SkTypeface>,4>,4> styled;
	// What the faces were loaded from, by the number each has: a program may ask for it after the library has changed.
	std::map<uint32_t,FontSource> sources;
	mutable std::mutex sources_lock;

	void note_source(const SkTypeface &face,FontSource source)
	{
		std::lock_guard guard(sources_lock);
		sources.insert_or_assign(face.uniqueID(),std::move(source));
	}
	// Optional host faces that supply glyphs the bundled family lacks; only the general (non-qualified) text path uses them.
	std::vector<sk_sp<SkTypeface>> fallbacks;
	// The ascent and descent of each at a size of one.
	std::vector<std::array<float,2>> fallback_cells;
	std::mutex programs_lock;
	std::map<uint32_t,bool> programs;
	sk_sp<SkFontMgr> manager=SkFontMgr_New_Custom_Empty();

	// A font of the program or of the system, with what GDI measures by: the ascent and descent of its cell and the space between lines, for
	// one unit of size.
	struct LibraryFace {
		sk_sp<SkTypeface> face;
		float ascent=0,descent=0,leading=0;
		bool fixed=false,embolden=false,slant=false;
	};
	FontLibrary fonts;
	std::mutex library_lock;
	std::map<std::u16string,LibraryFace> library;
	uint32_t library_state=0;

	// The families the bundled fonts stand for, whatever else is installed.
	static bool stands_for(const std::string &name)
	{
		static const std::initializer_list<const char *> names{"","arial","courier","courier new","fixedsys","helv","helvetica","liberation mono","liberation sans",
			"liberation serif","microsoft sans serif","ms sans serif","ms serif","ms shell dlg","ms shell dlg 2","raven sans","segoe ui","system","tahoma",
			"terminal","times","times new roman"};
		return std::find(names.begin(),names.end(),name)!=names.end();
	}

	static LibraryFace open_library_face(SkFontMgr &loader,const FontSource &source)
	{
		LibraryFace result{.fixed=source.fixed};
		result.face=source.bytes ? loader.makeFromData(SkData::MakeWithCopy(source.bytes->data(),source.bytes->size()),source.index) :
			loader.makeFromFile(source.path.c_str(),source.index);
		if (!result.face) return result;
		// The cell is that of the Windows measures of the OS/2 table; the gap of the hhea table is what is left of it beyond the cell.
		std::array<uint8_t,78> os2{}; std::array<uint8_t,10> hhea{};
		const auto units=float(std::max(result.face->getUnitsPerEm(),1));
		const auto word=[](const auto &table,size_t at) { return uint16_t(table[at]<<8|table[at+1]); };
		if (result.face->getTableData(0x4f532f32,0,os2.size(),os2.data())==os2.size()) {
			result.ascent=float(word(os2,74))/units; result.descent=float(word(os2,76))/units;
		}
		if (result.ascent+result.descent<=0) {
			SkFontMetrics source_metrics; SkFont(result.face,1.0f).getMetrics(&source_metrics);
			result.ascent=-source_metrics.fAscent; result.descent=source_metrics.fDescent;
		}
		if (result.face->getTableData(0x68686561,0,hhea.size(),hhea.data())==hhea.size()) {
			const float line=float(int16_t(word(hhea,4))-int16_t(word(hhea,6))+int16_t(word(hhea,8)))/units;
			result.leading=std::max(0.0f,line-result.ascent-result.descent);
		}
		return result;
	}

	// The face of the font library a name stands for; one without a typeface when the bundled families draw it.
	LibraryFace library_face(std::u16string_view name,const std::string &lower,uint32_t weight,bool italic)
	{
		if (!fonts.find) return {};
		std::lock_guard guard(library_lock);
		if (const auto now=fonts.state(); now!=library_state) { library.clear(); library_state=now; }
		std::u16string key(name);
		key+=char16_t(1+std::min(weight,1000u)); key+=char16_t(italic ? 2 : 1);
		if (const auto found=library.find(key); found!=library.end()) return found->second;
		LibraryFace result;
		if (const auto source=fonts.find(name,weight,italic,stands_for(lower))) {
			result=open_library_face(*manager,*source);
			if (result.face) note_source(*result.face,*source);
			// GDI thickens a face for a bold text and slants it for an italic one when the family has none of its own.
			result.embolden=weight>=600 && source->weight<600;
			result.slant=italic && !source->italic;
		}
		return library.emplace(std::move(key),std::move(result)).first->second;
	}

	// The least size of a font, and the least height of a cell.
	static constexpr int32_t least_size=2;

	// The ascent, descent and line gap of a font at its size.
	struct Cell {
		float ascent,descent,leading;
	};
	Cell cell(const SkFont &font)
	{
		{
			std::lock_guard guard(library_lock);
			for (const auto &[key,own] : library)
				if (own.face && own.face.get()==font.getTypeface())
					return {own.ascent*font.getSize(),own.descent*font.getSize(),own.leading*font.getSize()};
		}
		SkFontMetrics source; font.getMetrics(&source);
		return {-source.fAscent,source.fDescent,source.fLeading};
	}

	// The cell of a logical font. A height above zero is the whole cell's, whatever size its letters are drawn at.
	Cell cell(const SkFont &font,std::span<const uint8_t,92> definition)
	{
		const auto height=int32_t(field(definition,0));
		auto result=cell(font);
		if (const float whole=result.ascent+result.descent; height>=least_size && whole>0) {
			const float scale=float(height)/whole;
			result={std::round(result.ascent*scale),float(height)-std::round(result.ascent*scale),result.leading*scale};
			if (!whole_sizes(*font.getTypeface())) {
				// The two parts are rounded each by itself, from a scale of sixteen binary places, so the cell may miss the height by one.
				const auto units=cell(SkFont(font.refTypeface(),float(font.getTypeface()->getUnitsPerEm())));
				const auto ascent=int64_t(std::lround(units.ascent)),descent=int64_t(std::lround(units.descent));
				const int64_t step=int64_t(height)*65536/std::max<int64_t>(ascent+descent,1);
				result.ascent=float((ascent*step+0x8000)>>16);
				result.descent=float((descent*step+0x8000)>>16);
			}
		}
		// Half a pixel under the line is not a pixel.
		result.descent=std::ceil(result.descent-0.5f);
		return result;
	}

	void add_fallback(sk_sp<SkTypeface> face)
	{
		SkFont font(face,100.0f); SkFontMetrics source; font.getMetrics(&source);
		std::array<float,2> own{-source.fAscent/100,source.fDescent/100};
		// Faces for East Asian text leave much more room between lines than their letters take, which fill the square.
		std::array<uint8_t,4> typographic{};
		if (own[0]+own[1]>1.3f && face->getTableData(0x4f532f32,68,typographic.size(),typographic.data())==typographic.size()) {
			const auto units=float(face->getUnitsPerEm());
			own={float(int16_t(typographic[0]<<8|typographic[1]))/units,-float(int16_t(typographic[2]<<8|typographic[3]))/units};
		}
		fallback_cells.push_back(own);
		fallbacks.push_back(std::move(face));
	}

	// A fallback face beside a font: as large as fits in the font's cell, but never less than three quarters of the size that was asked for.
	SkFont linked(const SkFont &font,std::span<const uint8_t,92> definition,size_t index)
	{
		const auto [ascent,descent]=fallback_cells[index];
		const auto room=prepared(definition)->cell;
		const auto height=int32_t(field(definition,0));
		const float whole=std::round(room.ascent)+room.descent,asked=height<0 ? float(-height) : height>0 && ascent+descent>0 ? float(height)/(ascent+descent) : 16.0f;
		float size=std::floor((room.descent+0.5f)/std::max(descent,0.01f));
		size=std::min(size,std::ceil(whole/std::max(ascent+descent,0.01f)));
		while (size>1 && std::round(ascent*size)+std::ceil(descent*size-0.5f)>whole) --size;
		SkFont result(fallbacks[index],std::max({size,std::round(asked*0.75f),float(least_size)}));
		result.setEdging(font.getEdging()); result.setHinting(font.getHinting()); result.setSubpixel(false); result.setLinearMetrics(false);
		return result;
	}

	// Whether a TrueType face has programs that fit its letters to the pixels; one without is drawn as its outlines are, as GDI draws it.
	bool has_programs(const SkTypeface &face)
	{
		std::lock_guard guard(programs_lock);
		if (const auto known=programs.find(face.uniqueID()); known!=programs.end()) return known->second;
		std::array<uint8_t,2> most{};
		const bool found=!face.getTableSize(0x676c7966) || face.getTableData(0x6d617870,26,most.size(),most.data())!=most.size() || most[0] || most[1] ||
			face.getTableSize(0x70726570)>7;
		programs.emplace(face.uniqueID(),found);
		return found;
	}

	bool is_fixed(const SkTypeface *face)
	{
		if (std::any_of(styled[1].begin(),styled[1].end(),[&](const auto &own) { return own.get()==face; })) return true;
		std::lock_guard guard(library_lock);
		return std::any_of(library.begin(),library.end(),[&](const auto &own) { return own.second.face.get()==face && face && own.second.fixed; });
	}

	static bool contains_any(const std::string &name,std::initializer_list<const char *> words)
	{
		for (const auto *word : words)
			if (name.find(word)!=name.npos) return true;
		return false;
	}

	// What a logical font comes to: the face and size it is drawn with, the measured one too where there is one (the error that says why
	// not otherwise), and its measures. A program draws with the same few fonts all the time, so they are kept until the library changes.
	struct Prepared {
		SkFont logical;
		Cell cell;
		std::optional<SkFont> measured;
		size_t family=0;
		uint32_t refusal=0;
		TextMetrics metrics;
		// The width of each character below 256, asked of the face at its first use, as text_advances adds them up: the measured
		// face's and the logical one's; less than zero until then.
		struct Widths : std::array<std::atomic<float>,256> { Widths() { for (auto &width : *this) width.store(-1,std::memory_order_relaxed); } };
		mutable Widths measured_widths,logical_widths;
	};
	std::mutex prepared_lock;
	std::map<std::array<uint8_t,92>,std::shared_ptr<const Prepared>> kept_fonts;
	uint32_t kept_state=0;

	std::shared_ptr<const Prepared> prepared(std::span<const uint8_t,92> definition)
	{
		// The calls that draw one text ask for the same font several times over: each thread keeps the last one it was given. The number of
		// the renderer tells it from another that lay at the same address.
		struct Last { uint64_t renderer=0; uint32_t state=0; std::array<uint8_t,92> key{}; std::weak_ptr<const Prepared> font{}; };
		static thread_local Last last;
		const auto now=fonts.state ? fonts.state() : 0;
		if (last.renderer==number && last.state==now && std::equal(definition.begin(),definition.end(),last.key.begin()))
			if (auto known=last.font.lock()) return known;
		std::array<uint8_t,92> key;
		std::copy(definition.begin(),definition.end(),key.begin());
		auto known=prepared(key,now);
		last={number,now,key,known};
		return known;
	}
	const uint64_t number=[] { static std::atomic<uint64_t> given{0}; return ++given; }();

	std::shared_ptr<const Prepared> prepared(const std::array<uint8_t,92> &key,uint32_t now)
	{
		const std::span<const uint8_t,92> definition(key);
		std::lock_guard guard(prepared_lock);
		if (now!=kept_state) { kept_fonts.clear(); kept_state=now; }
		if (const auto found=kept_fonts.find(key); found!=kept_fonts.end()) return found->second;
		auto result=std::make_shared<Prepared>();
		result->logical=find_logical(definition);
		result->cell=cell(result->logical,definition);
		try {
			auto [font,family]=find_measured(definition);
			result->measured=font; result->family=family;
		} catch (const uint32_t &error) { result->refusal=error; }
		result->metrics=result->measured ? measured_metrics(*result->measured,result->family) : logical_metrics(*result);
		if (kept_fonts.size()>=512) kept_fonts.clear();
		return kept_fonts.emplace(key,std::move(result)).first->second;
	}

	SkFont logical(std::span<const uint8_t,92> definition) { return prepared(definition)->logical; }

	std::pair<SkFont,size_t> font(std::span<const uint8_t,92> definition)
	{
		const auto known=prepared(definition);
		if (!known->measured) throw known->refusal;
		return {*known->measured,known->family};
	}

	TextMetrics measured_metrics(const SkFont &font,size_t family)
	{
		SkFontMetrics source; font.getMetrics(&source);
		const auto rounded=[](float value) { return int32_t(std::lround(value)); };
		const auto ascent=rounded(-source.fAscent),descent=rounded(source.fDescent);
		std::array<uint8_t,96> table{};
		if (faces[family]->getTableData(0x4f532f32,0,table.size(),table.data())!=table.size())
			throw std::runtime_error("qualified font has no complete OS/2 metrics");
		const auto character=[&](size_t at) { return uint16_t((uint16_t(table[at])<<8)|table[at+1]); };
		return {ascent+descent,ascent,descent,rounded(-source.fAscent+source.fDescent-font.getSize()),rounded(source.fLeading),
			rounded(source.fAvgCharWidth),rounded(source.fMaxCharWidth),character(64),character(66),31,character(92),
			uint8_t(family==0 ? 39 : family==1 ? 54 : 23)};
	}

	TextMetrics logical_metrics(const Prepared &known)
	{
		const auto &font=known.logical; const auto &cell=known.cell;
		SkFontMetrics source; font.getMetrics(&source);
		const auto rounded=[](float value) { return int32_t(std::lround(value)); };
		const auto ascent=rounded(cell.ascent),descent=rounded(cell.descent);
		const auto average=source.fAvgCharWidth>0 ? source.fAvgCharWidth : font.getSize()*0.5f;
		const auto maximum=source.fMaxCharWidth>0 ? source.fMaxCharWidth : font.getSize();
		// Fixed-pitch faces report no variable-pitch flag.
		const bool fixed=is_fixed(font.getTypeface());
		return {ascent+descent,ascent,descent,std::max(0,rounded(cell.ascent+cell.descent-font.getSize())),rounded(cell.leading),
			rounded(average),rounded(maximum),32,255,31,32,uint8_t(fixed ? 0x36 : 0x27)};
	}

	// The runs drawn last, by all that says how they look. The older half goes when the newer one is full.
	using Runs=std::unordered_map<std::string,std::shared_ptr<const Run>>;
	std::mutex runs_lock;
	Runs runs,older_runs;
	size_t runs_bytes=0;
	uint32_t runs_state=0;
	static constexpr size_t most_run_bytes=4*1024*1024;

	std::shared_ptr<const Run> kept_run(const std::string &key)
	{
		std::lock_guard guard(runs_lock);
		if (const auto now=fonts.state ? fonts.state() : 0; now!=runs_state) { runs.clear(); older_runs.clear(); runs_bytes=0; runs_state=now; }
		if (const auto found=runs.find(key); found!=runs.end()) return found->second;
		const auto found=older_runs.find(key);
		if (found==older_runs.end()) return {};
		auto result=found->second;
		older_runs.erase(found);
		keep_run(key,result);
		return result;
	}
	// With runs_lock held.
	void keep_run(const std::string &key,std::shared_ptr<const Run> run)
	{
		const size_t bytes=key.size()+run->coverage.size();
		if (bytes>most_run_bytes/4) return;
		if (runs_bytes+bytes>most_run_bytes) { older_runs=std::move(runs); runs.clear(); runs_bytes=0; }
		if (runs.emplace(key,std::move(run)).second) runs_bytes+=bytes;
	}

	// Maps any logical font onto the bundled families and style, sizing it the way GDI does.
	SkFont find_logical(std::span<const uint8_t,92> definition)
	{
		const auto height=int32_t(field(definition,0)),weight=int32_t(field(definition,16));
		const bool italic=definition[20]!=0;
		const uint8_t quality=definition[26],pitch=definition[27];
		std::string name; std::u16string full;
		for (size_t i=0;i<32;++i) {
			const auto c=field(definition,28+i*2,2); if (!c) break;
			full.push_back(char16_t(c));
			name.push_back(c<128 ? char(c>='A' && c<='Z' ? c+32 : c) : '?');
		}
		size_t family=0;
		if (contains_any(name,{"courier","consolas","mono","fixed","lucida console","terminal","menlo","monaco","typewriter"}) || ((pitch&0x30)==0x30 && !contains_any(name,{"sans","arial","tahoma","segoe"})))
			family=1;
		else if (contains_any(name,{"times","serif","georgia","cambria","garamond","palatino","book antiqua","century"}) && !contains_any(name,{"sans"}))
			family=2;
		const size_t style=(weight>=600 ? 1U : 0U)|(italic ? 2U : 0U);
		// Dialogs laid out for Tahoma get Raven Sans, which has its widths and heights, when it is bundled. Like Tahoma it has
		// no italic, so an italic request keeps the upright face.
		const auto own=library_face(full,name,weight>0 ? uint32_t(weight) : 400,italic);
		sk_sp<SkTypeface> face=own.face;
		if (!face && (name=="tahoma" || name=="ms shell dlg 2" || name=="raven sans"))
			face=styled[3][style&1U];
		if (!face) face=styled[family][style];
		if (!face) face=styled[family][0];
		if (!face) face=faces[family];
		// Twelve points when no height is asked for.
		float size=height<0 ? float(-height) : 16.0f;
		if (height>0) {
			// A positive height is the whole cell, ascent plus descent.
			const auto whole=cell(SkFont(face,100.0f));
			size=float(height)/((whole.ascent+whole.descent)/100.0f);
		}
		SkFont result(face,std::max(whole_sizes(*face) ? std::round(size) : size,float(least_size)));
		result.setHinting(has_programs(*face) ? SkFontHinting::kFull : SkFontHinting::kNone); result.setSubpixel(false); result.setLinearMetrics(false);
		result.setEdging(quality==3 ? SkFont::Edging::kAlias : SkFont::Edging::kAntiAlias);
		if (own.face) {
			result.setEmbolden(own.embolden);
			if (own.slant) result.setSkewX(-0.25f);
		}
		return result;
	}

	// Letters are as wide as their size says, whole where programs fit them to the pixels and where the font asks for that in its head table.
	bool whole_sizes(const SkTypeface &face)
	{
		std::array<uint8_t,2> flags{};
		return has_programs(face) || face.getTableData(0x68656164,16,flags.size(),flags.data())!=flags.size() || (flags[1]&8);
	}

	// The font letters are drawn with: at a whole size, even where their widths are those of the size between two.
	SkFont drawn(const SkFont &font)
	{
		SkFont result=font;
		result.setSize(std::max(std::round(font.getSize()),float(least_size)));
		return result;
	}

	// Outlines that no program fits are sampled four times across a pixel: what covers less than half a sample leaves no trace.
	void settle(const SkFont &font,std::vector<uint8_t> &alpha)
	{
		if (font.getEdging()==SkFont::Edging::kAlias || whole_sizes(*font.getTypeface())) return;
		for (auto &value : alpha)
			if (value<32) value=0;
	}

	// The font of the measured subset a definition names; anything else is refused.
	std::pair<SkFont,size_t> find_measured(std::span<const uint8_t,92> definition)
	{
		const auto height=int32_t(field(definition,0));
		if (height>=0 || height < -256 || field(definition,4) || field(definition,8) || field(definition,12) ||
			(field(definition,16)!=400 && field(definition,16)!=0) || definition[20] || definition[21] || definition[22] ||
			definition[23] || definition[24] || definition[25] || definition[26]!=3 || definition[27]) throw uint32_t(120);
		std::string name;
		for (size_t i=0;i<32;++i) {
			const auto c=field(definition,28+i*2,2); if (!c) break;
			if (c>127) throw uint32_t(120);
			name.push_back(char(c>='A' && c<='Z' ? c+32 : c));
		}
		size_t family;
		if (name=="liberation sans" || name=="arial") family=0;
		else if (name=="liberation mono" || name=="courier new") family=1;
		else if (name=="liberation serif" || name=="times new roman") family=2;
		else throw uint32_t(120);
		// A font of that name the program brought is drawn as it is.
		if (library_face(std::u16string(name.begin(),name.end()),name,400,false).face) throw uint32_t(120);
		SkFont result(faces[family],SkScalar(-height));
		result.setHinting(SkFontHinting::kFull); result.setSubpixel(false); result.setLinearMetrics(false);
		result.setEdging(SkFont::Edging::kAntiAlias);
		return {result,family};
	}
};

TextRenderer::TextRenderer(const std::string &directory,FontLibrary fonts) : state(std::make_unique<State>())
{
	state->fonts=std::move(fonts);
	const auto &manager=state->manager;
	const auto load=[&](const char *name) {
		const std::string path=directory+"/"+name;
		auto face=manager->makeFromFile(path.c_str());
		if (face) state->note_source(*face,FontSource{.path=path});
		return face;
	};
	const std::array<const char *,3> files{"LiberationSans-Regular.ttf","LiberationMono-Regular.ttf","LiberationSerif-Regular.ttf"};
	for (size_t i=0;i<files.size();++i) {
		state->faces[i]=load(files[i]);
		if (!state->faces[i]) throw std::runtime_error("cannot load qualified native font file");
		state->styled[i][0]=state->faces[i];
	}
	const std::array<std::array<const char *,3>,3> styles{{
		{"LiberationSans-Bold.ttf","LiberationSans-Italic.ttf","LiberationSans-BoldItalic.ttf"},
		{"LiberationMono-Bold.ttf","LiberationMono-Italic.ttf","LiberationMono-BoldItalic.ttf"},
		{"LiberationSerif-Bold.ttf","LiberationSerif-Italic.ttf","LiberationSerif-BoldItalic.ttf"}}};
	for (size_t family=0;family<3;++family)
		for (size_t style=0;style<3;++style)
			state->styled[family][style+1]=load(styles[family][style]);
	state->styled[3][0]=load("RavenSans-Regular.ttf");
	state->styled[3][1]=load("RavenSans-Bold.ttf");
	// The own face first, so that what most fonts lack looks the same on every system.
	state->add_fallback(state->faces[0]);
	for (const auto *path : {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf","/usr/local/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"})
		if (auto face=manager->makeFromFile(path)) state->add_fallback(std::move(face));
}

TextRenderer::~TextRenderer() = default;

TextMetrics TextRenderer::metrics(std::span<const uint8_t,92> definition)
{
	const auto known=state->prepared(definition);
	if (!known->measured) throw known->refusal;
	return known->metrics;
}

// Whether text has only characters the measured fonts were measured with.
static bool measured_text(std::span<const uint16_t> text)
{
	return std::all_of(text.begin(),text.end(),[](uint16_t c) {
		return (c>=32 && c<=126) || (c>=0x00a0 && c<=0x024f) || (c>=0x0370 && c<=0x03ff) || (c>=0x1e00 && c<=0x1eff);
	});
}

static std::vector<SkGlyphID> glyphs(const SkFont &font,std::span<const uint16_t> text)
{
	if (text.size()>4096) throw uint32_t(87);
	if (!measured_text(text)) throw uint32_t(120);
	std::vector<SkGlyphID> result(text.size());
	const auto count=font.textToGlyphs(text.data(),text.size_bytes(),SkTextEncoding::kUTF16,result);
	if (count!=text.size()) throw uint32_t(120);
	for (const auto glyph : result) if (!glyph) throw uint32_t(120);
	return result;
}

TextExtent TextRenderer::extent(std::span<const uint8_t,92> definition,std::span<const uint16_t> text)
{
	auto [font,family]=state->font(definition); (void)family;
	const auto ids=glyphs(font,text); std::vector<SkScalar> widths(ids.size()); font.getWidths(ids,widths);
	float width=0; for (const auto value : widths) width+=value;
	return {int32_t(std::lround(width)),metrics(definition).height};
}

std::vector<uint8_t> TextRenderer::mask(std::span<const uint8_t,92> definition,std::span<const uint16_t> text,
	uint32_t width,uint32_t height,int32_t x,int32_t y,std::span<const std::array<int32_t,2>> positions)
{
	if (!width || !height || width>8192 || height>8192 || uint64_t(width)*height>16*1024*1024) throw uint32_t(87);
	auto [font,family]=state->font(definition); (void)family;
	const auto ids=glyphs(font,text);
	font.setEdging(SkFont::Edging::kAlias);
	std::vector<uint8_t> coverage(size_t(width)*height);
	SkBitmap bitmap;
	if (!bitmap.installPixels(SkImageInfo::MakeA8(int(width),int(height)),coverage.data(),width)) throw std::bad_alloc();
	SkCanvas canvas(bitmap); SkPaint paint; paint.setColor(SK_ColorBLACK);
	const auto ascent=metrics(definition).ascent;
	if(positions.empty())canvas.drawSimpleText(text.data(),text.size_bytes(),SkTextEncoding::kUTF16,SkScalar(x),SkScalar(int64_t(y)+ascent),font,paint);
	else{
		if(positions.size()!=ids.size())throw uint32_t(87);
		std::vector<SkPoint> points;points.reserve(positions.size());
		for(const auto &position:positions)points.push_back({SkScalar(int64_t(x)+position[0]),SkScalar(int64_t(y)+ascent+position[1])});
		canvas.drawGlyphs({ids.data(),ids.size()},{points.data(),points.size()},{0,0},font,paint);
	}
	for (auto &value : coverage) {
		if (value!=0 && value!=255) throw std::runtime_error("qualified monochrome text produced intermediate coverage");
		value&=1;
	}
	return coverage;
}

std::vector<uint8_t> TextRenderer::smooth(std::span<const uint8_t,92> definition,std::span<const uint16_t> text,
	uint32_t width,uint32_t height,int32_t x,int32_t y)
{
	if (!width || !height || width>8192 || height>8192 || uint64_t(width)*height>16*1024*1024) throw uint32_t(87);
	auto [font,family]=state->font(definition); (void)family;
	font.setEdging(SkFont::Edging::kAntiAlias);
	std::vector<uint8_t> alpha(size_t(width)*height);
	SkBitmap bitmap;
	if (!bitmap.installPixels(SkImageInfo::MakeA8(int(width),int(height)),alpha.data(),width)) throw std::bad_alloc();
	SkCanvas canvas(bitmap); canvas.clear(SK_ColorTRANSPARENT); SkPaint paint; paint.setColor(SK_ColorBLACK); paint.setAntiAlias(true);
	canvas.drawSimpleText(text.data(),text.size_bytes(),SkTextEncoding::kUTF16,SkScalar(x),SkScalar(int64_t(y)+metrics(definition).ascent),font,paint);
	return alpha;
}

std::vector<int32_t> TextRenderer::advances(std::span<const uint8_t,92> definition,std::span<const uint16_t> text)
{
	auto [font,family]=state->font(definition);(void)family;
	const auto ids=glyphs(font,text);std::vector<SkScalar> widths(ids.size());font.getWidths(ids,widths);
	std::vector<int32_t> result;result.reserve(widths.size());float total=0;
	for(const auto width:widths){total+=width;result.push_back(int32_t(std::lround(total)));}
	return result;
}

std::shared_ptr<const TextRenderer::Run> TextRenderer::run(std::span<const uint8_t,92> definition,std::span<const uint16_t> text,bool are_glyphs,
	uint32_t width,uint32_t height,int32_t origin_x,int32_t origin_y,std::span<const int32_t> offsets)
{
	std::string key;
	key.reserve(definition.size()+24+text.size_bytes()+offsets.size_bytes());
	key.append(reinterpret_cast<const char *>(definition.data()),definition.size());
	const std::array<uint32_t,6> place{are_glyphs,width,height,uint32_t(origin_x),uint32_t(origin_y),uint32_t(text.size())};
	key.append(reinterpret_cast<const char *>(place.data()),sizeof place);
	key.append(reinterpret_cast<const char *>(text.data()),text.size_bytes());
	key.append(reinterpret_cast<const char *>(offsets.data()),offsets.size_bytes());
	if (auto kept=state->kept_run(key)) return kept;
	auto result=std::make_shared<Run>();
	auto &coverage=result->coverage;
	// Qualified fonts keep their measured monochrome glyphs; everything else is anti-aliased.
	if (!are_glyphs && state->prepared(definition)->measured && measured_text(text))
		try {
			std::vector<std::array<int32_t,2>> positions;
			for (const auto offset : offsets) positions.push_back({offset,0});
			coverage=mask(definition,text,width,height,origin_x,origin_y,positions);
			for (auto &value : coverage) value=value ? 255 : 0;
		} catch (const uint32_t &) { coverage.clear(); }
	if (coverage.empty())
		coverage=are_glyphs ? render_glyphs(definition,text,width,height,origin_x,origin_y,offsets) :
			render(definition,text,width,height,origin_x,origin_y,offsets);
	result->left=width; result->top=height;
	for (uint32_t row=0;row<height;++row) {
		const auto line=std::span(coverage).subspan(size_t(row)*width,width);
		const auto inked=[](uint8_t value) { return value!=0; };
		const auto first=std::find_if(line.begin(),line.end(),inked);
		if (first==line.end()) continue;
		const auto last=std::find_if(line.rbegin(),line.rend(),inked).base();
		result->left=std::min(result->left,uint32_t(first-line.begin())); result->right=std::max(result->right,uint32_t(last-line.begin()));
		result->top=std::min(result->top,row); result->bottom=row+1;
	}
	std::lock_guard guard(state->runs_lock);
	state->keep_run(key,result);
	return result;
}

// The glyphs for UTF-16 text; characters the face lacks come from a fallback face when one has them, otherwise they use the
// replacement glyph, and controls draw nothing.
struct Resolved {
	SkGlyphID id=0;
	int fallback=-1;
};

// The glyph of a character, or of a pair of surrogates. The characters of a symbol font lie in the private use area, at the byte that names each.
static SkGlyphID glyph_of(const SkFont &font,const uint16_t *text,bool pair)
{
	SkGlyphID id=0;
	font.textToGlyphs(text,pair ? 4 : 2,SkTextEncoding::kUTF16,{&id,1});
	if (id || pair || *text<32 || *text>255) return id;
	const auto symbol=uint16_t(0xf000|*text);
	font.textToGlyphs(&symbol,2,SkTextEncoding::kUTF16,{&id,1});
	return id;
}

static std::vector<Resolved> logical_glyphs(const SkFont &font,std::span<const uint16_t> text,const std::vector<sk_sp<SkTypeface>> &fallbacks)
{
	std::vector<Resolved> result(text.size());
	std::vector<uint16_t> printable;
	for (size_t i=0;i<text.size();++i) {
		const uint16_t c=text[i];
		printable.push_back(c<32 ? 32 : c);
	}
	// Surrogate pairs map to one glyph; the second unit keeps glyph 0 so positions stay unit-indexed.
	printable.push_back(0);
	for (size_t i=0;i+1<printable.size();++i) {
		SkGlyphID id=glyph_of(font,&printable[i],printable[i]>=0xd800 && printable[i]<=0xdbff && printable[i+1]>=0xdc00 && printable[i+1]<=0xdfff);
		result[i].id=id;
		if (id || text[i]<32 || (text[i]>=0xdc00 && text[i]<=0xdfff)) continue;
		for (size_t index=0;index<fallbacks.size();++index) {
			SkFont alternative(fallbacks[index],font.getSize());
			alternative.textToGlyphs(&printable[i],(printable[i]>=0xd800 && printable[i]<=0xdbff && printable[i+1]>=0xdc00 && printable[i+1]<=0xdfff) ? 4 : 2,SkTextEncoding::kUTF16,{&id,1});
			if (id) { result[i]={id,int(index)}; break; }
		}
	}
	return result;
}

// Advance of every resolved glyph in the face that supplies it.
template<typename Linked>
static std::vector<SkScalar> resolved_widths(const SkFont &font,const std::vector<Resolved> &ids,const Linked &linked)
{
	std::vector<SkScalar> widths(ids.size(),0);
	for (size_t i=0;i<ids.size();++i) {
		if (ids[i].fallback<0) {
			font.getWidths({&ids[i].id,1},{&widths[i],1});
		} else {
			linked(size_t(ids[i].fallback)).getWidths({&ids[i].id,1},{&widths[i],1});
		}
		widths[i]=std::round(widths[i]);
	}
	return widths;
}


// The Marlett symbol face is drawn procedurally: frame parts, check marks, arrows and caption glyphs on a square cell. Webdings is drawn
// the same way for the glyphs the two faces share: the four triangles ('3' to '6') and the close cross ('r').
static bool face_named(std::span<const uint8_t,92> definition,std::string_view name)
{
	for (size_t i=0;i<=name.size();++i) {
		auto c=field(definition,28+i*2,2);
		if (c>='A' && c<='Z') c+=32;
		if (c!=(i<name.size() ? uint32_t(uint8_t(name[i])) : 0)) return false;
	}
	return true;
}

static bool is_webdings(std::span<const uint8_t,92> definition)
{
	return face_named(definition,"webdings");
}

static bool is_marlett(std::span<const uint8_t,92> definition)
{
	return face_named(definition,"marlett") || is_webdings(definition);
}

static int32_t marlett_size(std::span<const uint8_t,92> definition)
{
	const auto height=int32_t(field(definition,0));
	return std::max<int32_t>(height<0 ? -height : height,4);
}

static void marlett_glyph(std::vector<uint8_t> &alpha,uint32_t stride,int32_t left,int32_t top,int32_t size,char16_t glyph,uint32_t width,uint32_t height)
{
	const auto put=[&](int32_t x,int32_t y) {
		x+=left; y+=top;
		if (x>=0 && y>=0 && uint32_t(x)<width && uint32_t(y)<height) alpha[size_t(y)*stride+uint32_t(x)]=255;
	};
	const auto box=[&](int32_t x0,int32_t y0,int32_t x1,int32_t y1) { for (int32_t y=y0;y<y1;++y) for (int32_t x=x0;x<x1;++x) put(x,y); };
	const auto line=[&](int32_t x0,int32_t y0,int32_t x1,int32_t y1,int32_t thickness) {
		const int32_t dx=std::abs(x1-x0),dy=std::abs(y1-y0),sx=x0<x1 ? 1 : -1,sy=y0<y1 ? 1 : -1;
		int32_t error=dx-dy;
		for (;;) {
			box(x0,y0,x0+thickness,y0+thickness);
			if (x0==x1 && y0==y1) break;
			const int32_t twice=2*error;
			if (twice>-dy) { error-=dy; x0+=sx; }
			if (twice<dx) { error+=dx; y0+=sy; }
		}
	};
	const int32_t s=size;
	const int32_t thick=std::max(1,s/8);
	// Distance of a cell pixel from the circle of the given diameter, used by the radio button rings.
	const auto ring=[&](int32_t inset,bool upper_left,bool lower_right,bool fill) {
		const double center=(s-1)/2.0,outer=(s-2*inset)/2.0;
		for (int32_t y=0;y<s;++y)
			for (int32_t x=0;x<s;++x) {
				const double dx=x-center,dy=y-center,distance=std::sqrt(dx*dx+dy*dy);
				const bool in_disc=distance<=outer-0.2,on_ring=in_disc && distance>outer-1.4;
				const bool toward_upper_left=(dx+dy)<0;
				if (fill ? in_disc : (on_ring && (toward_upper_left ? upper_left : lower_right))) put(x,y);
			}
	};
	switch (glyph) {
	case 'c': line(0,0,s-2,0,1); line(0,0,0,s-2,1); break;
	case 'd': line(0,s-1,s-1,s-1,1); line(s-1,0,s-1,s-1,1); break;
	case 'e': line(1,1,s-3,1,1); line(1,1,1,s-3,1); break;
	case 'f': line(1,s-2,s-2,s-2,1); line(s-2,1,s-2,s-2,1); break;
	case 'g': box(2,2,s-2,s-2); break;
	case 'b': line(s/5,s/2,s*2/5,s*7/10,thick); line(s*2/5,s*7/10,s*4/5,s*3/10,thick); break;
	case 'j': ring(0,false,true,false); break;
	case 'k': ring(0,true,false,false); break;
	case 'l': ring(1,false,true,false); break;
	case 'm': ring(1,true,false,false); break;
	case 'n': ring(2,false,false,true); break;
	case 'i': case 'h': ring(s/4,false,false,true); break;
	case 'a': line(s/5,s/2,s*2/5,s*7/10,thick); line(s*2/5,s*7/10,s*4/5,s*3/10,thick); break;
	case 'r': line(s/5,s/5,s*4/5-thick,s*4/5-thick,thick); line(s*4/5-thick,s/5,s/5,s*4/5-thick,thick); break;
	case '0': box(s/5,s*3/4,s*3/5,s*3/4+std::max(2,thick)); break;
	case '1': box(s/5,s/5,s*4/5,s/5+std::max(2,thick)); line(s/5,s/5,s/5,s*4/5,1); line(s*4/5-1,s/5,s*4/5-1,s*4/5,1); line(s/5,s*4/5-1,s*4/5-1,s*4/5-1,1); break;
	case '2': box(s*2/5,s/5,s*4/5,s/5+std::max(2,thick)); line(s*4/5-1,s/5,s*4/5-1,s*3/5,1); line(s/5,s*2/5,s*3/5,s*2/5,2); line(s/5,s*2/5,s/5,s*4/5,1); line(s*3/5-1,s*2/5,s*3/5-1,s*4/5,1); line(s/5,s*4/5-1,s*3/5,s*4/5-1,1); break;
	case '3': for (int32_t i=0;i<=s/4;++i) line(s*3/8+i,s/2-i,s*3/8+i,s/2+i,1); break;
	case '4': for (int32_t i=0;i<=s/4;++i) line(s*5/8-i,s/2-i,s*5/8-i,s/2+i,1); break;
	case '5': for (int32_t i=0;i<=s/4;++i) line(s/2-i,s*3/8+i,s/2+i,s*3/8+i,1); break;
	case '6': for (int32_t i=0;i<=s/4;++i) line(s/2-i,s*5/8-i,s/2+i,s*5/8-i,1); break;
	case 'o': case 'p': case 'x': case 'y':
		// Size grip: diagonal dotted stripes toward the lower right corner.
		for (int32_t k=1;k<=3;++k) line(s-1-k*s/4,s-1,s-1,s-1-k*s/4,1);
		break;
	default: break;
	}
}

TextMetrics TextRenderer::logical_metrics(std::span<const uint8_t,92> definition)
{
	if (is_marlett(definition)) {
		const auto size=marlett_size(definition);
		return {size,size,0,0,0,size,size,32,255,31,32,0x32};
	}
	// Fonts inside the qualified subset keep their measured OS/2 metrics.
	return state->prepared(definition)->metrics;
}

std::vector<uint8_t> TextRenderer::logical_table(std::span<const uint8_t,92> definition,uint32_t tag)
{
	if (is_marlett(definition)) return {};
	const auto font=state->logical(definition);
	const auto *face=font.getTypeface();
	const size_t size=face ? face->getTableSize(tag) : 0;
	std::vector<uint8_t> bytes(size);
	if (size && face->getTableData(tag,0,size,bytes.data())!=size) bytes.clear();
	return bytes;
}

std::vector<std::pair<uint16_t,uint16_t>> TextRenderer::logical_characters(std::span<const uint8_t,92> definition)
{
	std::vector<std::pair<uint16_t,uint16_t>> result;
	if (is_marlett(definition)) {
		for (uint16_t c=32;c<127;++c) result.emplace_back(c,c);
		return result;
	}
	std::vector<uint16_t> characters;
	for (uint32_t c=32;c<0xfffe;++c) if (c<0xd800 || c>0xdfff) characters.push_back(uint16_t(c));
	std::vector<SkGlyphID> glyphs(characters.size());
	state->logical(definition).textToGlyphs(characters.data(),characters.size()*2,SkTextEncoding::kUTF16,{glyphs.data(),glyphs.size()});
	for (size_t i=0;i<glyphs.size();++i) if (glyphs[i]) result.emplace_back(characters[i],glyphs[i]);
	return result;
}

std::vector<TextRenderer::KerningPair> TextRenderer::logical_kerning(std::span<const uint8_t,92> definition)
{
	const auto table=logical_table(definition,0x6b65726e);
	const auto word=[&](size_t at) { return at+2<=table.size() ? uint16_t(table[at]<<8|table[at+1]) : uint16_t(0); };
	if (table.size()<4 || word(0)) return {};
	const auto font=state->logical(definition);
	const double scale=double(font.getSize())/std::max(font.getTypeface()->getUnitsPerEm(),1);
	// A glyph is named by the first character that leads to it.
	std::map<uint16_t,uint16_t> drawn;
	for (const auto &[character,glyph] : logical_characters(definition)) drawn.emplace(glyph,character);
	std::vector<KerningPair> result;
	size_t at=4;
	for (uint32_t index=0;index<word(2) && at+14<=table.size();++index) {
		const size_t length=word(at+2); const uint32_t coverage=word(at+4);
		// Pairs of horizontal text with their amounts, and not the least ones or those across the line.
		if ((coverage & 0xff07)==1)
			for (uint32_t pair=0;pair<word(at+6) && at+14+pair*6+6<=table.size();++pair) {
				const size_t entry=at+14+pair*6;
				const auto amount=int32_t(std::lround(int16_t(word(entry+4))*scale));
				const auto first=drawn.find(word(entry)),second=drawn.find(word(entry+2));
				if (first!=drawn.end() && second!=drawn.end()) result.push_back({first->second,second->second,amount});
			}
		if (length<14) break;
		at+=length;
	}
	return result;
}

std::vector<uint8_t> TextRenderer::logical_file(std::span<const uint8_t,92> definition,bool &collection)
{
	collection=false;
	if (is_marlett(definition)) return {};
	const auto font=state->logical(definition);
	const auto *face=font.getTypeface();
	int index=0;
	const auto stream=face ? face->openStream(&index) : nullptr;
	if (!stream || !stream->hasLength() || stream->getLength()>(256u<<20)) return {};
	std::vector<uint8_t> bytes(stream->getLength());
	if (stream->read(bytes.data(),bytes.size())!=bytes.size()) return {};
	collection=bytes.size()>=4 && bytes[0]=='t' && bytes[1]=='t' && bytes[2]=='c' && bytes[3]=='f';
	return bytes;
}

TextRenderer::FaceUse TextRenderer::logical_face(std::span<const uint8_t,92> definition)
{
	if (is_marlett(definition)) return {};
	const auto font=state->logical(definition);
	return font.getTypeface() ? FaceUse{font.getTypeface()->uniqueID(),font.isEmbolden(),font.getSkewX()!=0} : FaceUse{};
}

std::optional<FontSource> TextRenderer::face_source(uint32_t face) const
{
	std::lock_guard guard(state->sources_lock);
	const auto found=state->sources.find(face);
	return found==state->sources.end() ? std::nullopt : std::optional(found->second);
}

uint32_t TextRenderer::logical_units_per_em(std::span<const uint8_t,92> definition)
{
	if (is_marlett(definition)) return 0;
	const auto font=state->logical(definition);
	return font.getTypeface() ? uint32_t(font.getTypeface()->getUnitsPerEm()) : 0;
}

std::vector<int32_t> TextRenderer::logical_advances(std::span<const uint8_t,92> definition,std::span<const uint16_t> text)
{
	if (is_marlett(definition)) {
		std::vector<int32_t> result;
		const auto size=marlett_size(definition);
		for (size_t i=0;i<text.size();++i) result.push_back(int32_t((i+1)*size));
		return result;
	}
	auto font=state->logical(definition);
	const auto ids=logical_glyphs(font,text,state->fallbacks);
	const auto linked=[&](size_t index) { return state->linked(font,definition,index); };
	const auto widths=resolved_widths(font,ids,linked);
	std::vector<int32_t> result; result.reserve(ids.size());
	// Prefixes round the running float sum, like the qualified measurement, so widths never drift per glyph.
	float total=0;
	for (size_t i=0;i<ids.size();++i) {
		if (text[i]>=32 && !(text[i]>=0xdc00 && text[i]<=0xdfff)) total+=widths[i];
		result.push_back(int32_t(std::lround(total)));
	}
	return result;
}

std::vector<int32_t> TextRenderer::text_advances(std::span<const uint8_t,92> definition,std::span<const uint16_t> text)
{
	const auto known=state->prepared(definition);
	const bool plain=!is_marlett(definition) && std::all_of(text.begin(),text.end(),[](uint16_t unit) { return unit>=32 && unit<256; });
	const auto summed=[&](auto &kept,const auto &width_of) {
		std::vector<int32_t> result;result.reserve(text.size());float total=0;
		for (const auto unit : text) {
			auto width=kept[unit].load(std::memory_order_relaxed);
			if (width<0) { width=width_of(unit); if (width>=0) kept[unit].store(width,std::memory_order_relaxed); }
			total+=width;
			result.push_back(int32_t(std::lround(total)));
		}
		return result;
	};
	if (known->measured && measured_text(text))
		try {
			if (!plain) return advances(definition,text);
			std::optional<SkFont> face;
			return summed(known->measured_widths,[&](uint16_t unit) {
				if (!face) face=state->font(definition).first;
				const auto ids=glyphs(*face,{&unit,1});SkScalar width=0;face->getWidths(ids,{&width,1});
				return width;
			});
		} catch (const uint32_t &) {}
	if (!plain) return logical_advances(definition,text);
	return summed(known->logical_widths,[&](uint16_t unit) {
		const auto ids=logical_glyphs(known->logical,{&unit,1},state->fallbacks);
		return resolved_widths(known->logical,ids,[&](size_t index) { return state->linked(known->logical,definition,index); }).front();
	});
}

std::vector<uint8_t> TextRenderer::render(std::span<const uint8_t,92> definition,std::span<const uint16_t> text,
	uint32_t width,uint32_t height,int32_t origin_x,int32_t origin_y,std::span<const int32_t> offsets)
{
	if (!width || !height || width>16384 || height>16384 || uint64_t(width)*height>32*1024*1024) throw uint32_t(87);
	if (is_marlett(definition)) {
		std::vector<uint8_t> alpha(size_t(width)*height);
		const auto size=marlett_size(definition);
		const bool webdings=is_webdings(definition);
		for (size_t i=0;i<text.size();++i) {
			const auto glyph=char16_t(text[i]);
			if (webdings && glyph!='r' && (glyph<'3' || glyph>'6')) continue;
			marlett_glyph(alpha,width,(offsets.empty() ? int32_t(i)*size : offsets[i])+origin_x,origin_y,size,glyph,width,height);
		}
		return alpha;
	}
	auto font=state->logical(definition);
	const auto ids=logical_glyphs(font,text,state->fallbacks);
	std::vector<uint8_t> alpha(size_t(width)*height);
	SkBitmap bitmap;
	if (!bitmap.installPixels(SkImageInfo::MakeA8(int(width),int(height)),alpha.data(),width)) throw std::bad_alloc();
	SkCanvas canvas(bitmap); canvas.clear(SK_ColorTRANSPARENT);
	SkPaint paint; paint.setColor(SK_ColorBLACK); paint.setAntiAlias(font.getEdging()!=SkFont::Edging::kAlias);
	const auto baseline=SkScalar(origin_y)+SkScalar(std::lround(state->prepared(definition)->cell.ascent));
	const auto linked=[&](size_t index) { return state->linked(font,definition,index); };
	const auto widths=resolved_widths(font,ids,linked);
	std::vector<SkGlyphID> drawn; std::vector<SkPoint> points;
	SkScalar cursor=0;
	for (size_t i=0;i<ids.size();++i) {
		const SkScalar step=text[i]>=32 && !(text[i]>=0xdc00 && text[i]<=0xdfff) ? SkScalar(std::lround(widths[i])) : 0;
		const SkPoint at{SkScalar(origin_x)+(offsets.empty() ? cursor : SkScalar(offsets[i])),baseline};
		if (text[i]>=32 && ids[i].id) {
			if (ids[i].fallback<0) {
				drawn.push_back(ids[i].id);
				points.push_back(at);
			} else {
				canvas.drawGlyphs({&ids[i].id,1},{&at,1},{0,0},linked(size_t(ids[i].fallback)),paint);
			}
		}
		cursor+=step;
	}
	if (!drawn.empty()) canvas.drawGlyphs({drawn.data(),drawn.size()},{points.data(),points.size()},{0,0},state->drawn(font),paint);
	state->settle(font,alpha);
	return alpha;
}

// The symbol face draws its own shapes by character, so its glyph identifiers are the characters themselves.
std::vector<uint16_t> TextRenderer::logical_glyph_ids(std::span<const uint8_t,92> definition,std::span<const uint16_t> text)
{
	if (is_marlett(definition)) return std::vector<uint16_t>(text.begin(),text.end());
	const auto font=state->logical(definition);
	std::vector<uint16_t> result(text.size(),0);
	for (size_t i=0;i<text.size();++i) {
		// A surrogate pair names one glyph, which the leading unit carries; the trailing unit maps to none of its own.
		const bool pair=text[i]>=0xd800 && text[i]<=0xdbff && i+1<text.size() && text[i+1]>=0xdc00 && text[i+1]<=0xdfff;
		result[i]=glyph_of(font,&text[i],pair);
		if (pair) ++i;
	}
	return result;
}

uint32_t TextRenderer::logical_glyph_count(std::span<const uint8_t,92> definition)
{
	if (is_marlett(definition)) return 0x10000;
	const auto font=state->logical(definition);
	return font.getTypeface() ? uint32_t(font.getTypeface()->countGlyphs()) : 0;
}

std::vector<int32_t> TextRenderer::logical_glyph_advances(std::span<const uint8_t,92> definition,std::span<const uint16_t> glyphs)
{
	if (is_marlett(definition)) return std::vector<int32_t>(glyphs.size(),marlett_size(definition));
	const auto font=state->logical(definition);
	std::vector<SkGlyphID> ids(glyphs.begin(),glyphs.end());
	std::vector<SkScalar> widths(ids.size());
	font.getWidths(ids,widths);
	std::vector<int32_t> result; result.reserve(widths.size());
	for (const auto width : widths) result.push_back(int32_t(std::lround(width)));
	return result;
}

TextRenderer::GlyphBox TextRenderer::logical_glyph_box(std::span<const uint8_t,92> definition,uint16_t glyph)
{
	if (is_marlett(definition)) {
		const auto size=marlett_size(definition);
		return {0,-size,size,0,size};
	}
	const auto font=state->logical(definition);
	const SkGlyphID id=glyph;
	SkRect bounds; SkScalar width=0;
	font.getWidths({&id,1},{&width,1});
	state->drawn(font).getWidthsBounds({&id,1},{},{&bounds,1},nullptr);
	if (bounds.isEmpty()) return {0,0,0,0,int32_t(std::lround(width))};
	return {int32_t(std::floor(bounds.left())),int32_t(std::floor(bounds.top())),int32_t(std::ceil(bounds.right())),int32_t(std::ceil(bounds.bottom())),
		int32_t(std::lround(width))};
}

std::vector<uint8_t> TextRenderer::render_glyph_box(std::span<const uint8_t,92> definition,uint16_t glyph,const GlyphBox &box)
{
	const int64_t width=int64_t(box.right)-box.left,height=int64_t(box.bottom)-box.top;
	if (width<=0 || height<=0) return {};
	if (width>16384 || height>16384 || width*height>32*1024*1024) throw uint32_t(87);
	if (is_marlett(definition)) return render(definition,std::span<const uint16_t>(&glyph,1),uint32_t(width),uint32_t(height),0,0);
	auto font=state->logical(definition);
	std::vector<uint8_t> alpha(size_t(width*height));
	SkBitmap bitmap;
	if (!bitmap.installPixels(SkImageInfo::MakeA8(int(width),int(height)),alpha.data(),size_t(width))) throw std::bad_alloc();
	SkCanvas canvas(bitmap); canvas.clear(SK_ColorTRANSPARENT);
	SkPaint paint; paint.setColor(SK_ColorBLACK); paint.setAntiAlias(font.getEdging()!=SkFont::Edging::kAlias);
	const SkGlyphID id=glyph;
	const SkPoint at{SkScalar(-box.left),SkScalar(-box.top)};
	canvas.drawGlyphs({&id,1},{&at,1},{0,0},state->drawn(font),paint);
	state->settle(font,alpha);
	return alpha;
}

namespace {

// The path of one glyph, whose y grows downward, as the contours of a GlyphOutline.
struct OutlineWriter {
	using Outline=TextRenderer::GlyphOutline;
	using Point=Outline::Point;
	std::vector<Outline::Contour> &contours;
	bool all_cubic;

	static Point turned(SkPoint point) { return {point.fX,-point.fY}; }
	static bool same(Point a,Point b) { return a.x==b.x && a.y==b.y; }

	Outline::Part &part(Outline::Kind kind,bool fresh=false)
	{
		auto &parts=contours.back().parts;
		if (fresh || parts.empty() || parts.back().kind!=kind) parts.push_back({kind,{}});
		return parts.back();
	}

	Point last() const
	{
		const auto &own=contours.back();
		return own.parts.empty() ? own.start : own.parts.back().points.back();
	}

	void quadratic(Point control,Point to)
	{
		if (all_cubic) {
			const Point from=last();
			auto &points=part(Outline::cubic).points;
			points.push_back({(from.x+2*control.x)/3,(from.y+2*control.y)/3});
			points.push_back({(to.x+2*control.x)/3,(to.y+2*control.y)/3});
			points.push_back(to);
			return;
		}
		auto &parts=contours.back().parts;
		bool fresh=true;
		if (!parts.empty() && parts.back().kind==Outline::quadratic) {
			// Fonts leave the point halfway between two controls out; what comes back is that point to the 64th of a pixel.
			auto &points=parts.back().points;
			const Point before=points[points.size()-2],middle=points.back();
			if (std::abs((before.x+control.x)/2-middle.x)<=1/32.0f && std::abs((before.y+control.y)/2-middle.y)<=1/32.0f) {
				points.pop_back();
				fresh=false;
			}
		}
		auto &points=part(Outline::quadratic,fresh).points;
		points.push_back(control);
		points.push_back(to);
	}

	// A contour closes by itself, so a line back to its start is not written.
	void close()
	{
		if (contours.empty()) return;
		auto &own=contours.back();
		if (!own.parts.empty() && own.parts.back().kind==Outline::lines && same(own.parts.back().points.back(),own.start)) {
			own.parts.back().points.pop_back();
			if (own.parts.back().points.empty()) own.parts.pop_back();
		}
		if (own.parts.empty()) contours.pop_back();
	}

	void write(const SkPath &path)
	{
		const auto points=path.points();
		size_t at=0;
		for (const auto verb : path.verbs()) {
			switch (verb) {
			case SkPathVerb::kMove:
				close();
				contours.push_back({turned(points[at++]),{}});
				break;
			case SkPathVerb::kLine:
				part(Outline::lines).points.push_back(turned(points[at++]));
				break;
			case SkPathVerb::kQuad:
			case SkPathVerb::kConic:
				quadratic(turned(points[at]),turned(points[at+1]));
				at+=2;
				break;
			case SkPathVerb::kCubic:
				for (int index=0;index<3;++index) part(Outline::cubic).points.push_back(turned(points[at++]));
				break;
			case SkPathVerb::kClose:
				break;
			}
		}
		close();
	}
};

}

std::optional<TextRenderer::GlyphOutline> TextRenderer::glyph_outline(std::span<const uint8_t,92> definition,uint16_t value,bool is_glyph,
	std::span<const float,4> matrix,bool all_cubic,bool covered)
{
	if (is_marlett(definition)) return std::nullopt;
	auto font=state->logical(definition);
	Resolved glyph{value,-1};
	if (!is_glyph) glyph=logical_glyphs(font,std::span<const uint16_t>(&value,1),state->fallbacks)[0];
	if (glyph.fallback>=0) font=state->linked(font,definition,size_t(glyph.fallback));
	SkScalar width=0;
	font.getWidths({&glyph.id,1},{&width,1});
	GlyphOutline result{};
	result.advance={matrix[0]*width,matrix[1]*width};
	result.box.advance=int32_t(std::lround(result.advance.x));
	const auto own=state->drawn(font).getPath(glyph.id);
	if (!own) return std::nullopt;
	const auto path=own->makeTransform(SkMatrix::MakeAll(matrix[0],-matrix[2],0,-matrix[1],matrix[3],0,0,0,1));
	const auto bounds=path.computeTightBounds();
	if (path.isEmpty() || bounds.isEmpty()) return result;
	result.box={int32_t(std::floor(bounds.left())),int32_t(std::floor(bounds.top())),int32_t(std::ceil(bounds.right())),int32_t(std::ceil(bounds.bottom())),
		result.box.advance};
	OutlineWriter{result.contours,all_cubic}.write(path);
	if (!covered) return result;
	const int64_t across=int64_t(result.box.right)-result.box.left,down=int64_t(result.box.bottom)-result.box.top;
	if (across>16384 || down>16384 || across*down>32*1024*1024) throw uint32_t(87);
	result.coverage.resize(size_t(across*down));
	SkBitmap bitmap;
	if (!bitmap.installPixels(SkImageInfo::MakeA8(int(across),int(down)),result.coverage.data(),size_t(across))) throw std::bad_alloc();
	SkCanvas canvas(bitmap); canvas.clear(SK_ColorTRANSPARENT);
	SkPaint paint; paint.setColor(SK_ColorBLACK); paint.setAntiAlias(font.getEdging()!=SkFont::Edging::kAlias);
	canvas.translate(SkScalar(-result.box.left),SkScalar(-result.box.top));
	canvas.drawPath(path,paint);
	return result;
}

std::vector<uint8_t> TextRenderer::render_glyphs(std::span<const uint8_t,92> definition,std::span<const uint16_t> glyphs,
	uint32_t width,uint32_t height,int32_t origin_x,int32_t origin_y,std::span<const int32_t> offsets)
{
	if (is_marlett(definition)) return render(definition,glyphs,width,height,origin_x,origin_y,offsets);
	if (!width || !height || width>16384 || height>16384 || uint64_t(width)*height>32*1024*1024) throw uint32_t(87);
	auto font=state->logical(definition);
	std::vector<uint8_t> alpha(size_t(width)*height);
	SkBitmap bitmap;
	if (!bitmap.installPixels(SkImageInfo::MakeA8(int(width),int(height)),alpha.data(),width)) throw std::bad_alloc();
	SkCanvas canvas(bitmap); canvas.clear(SK_ColorTRANSPARENT);
	SkPaint paint; paint.setColor(SK_ColorBLACK); paint.setAntiAlias(font.getEdging()!=SkFont::Edging::kAlias);
	const auto baseline=SkScalar(origin_y)+SkScalar(std::lround(state->prepared(definition)->cell.ascent));
	std::vector<SkGlyphID> ids(glyphs.begin(),glyphs.end());
	std::vector<SkScalar> widths(ids.size());
	font.getWidths(ids,widths);
	std::vector<SkPoint> points(ids.size());
	SkScalar cursor=0;
	for (size_t i=0;i<ids.size();++i) {
		points[i]={SkScalar(origin_x)+(offsets.size()>i ? SkScalar(offsets[i]) : cursor),baseline};
		cursor+=SkScalar(std::lround(widths[i]));
	}
	if (!ids.empty()) canvas.drawGlyphs({ids.data(),ids.size()},{points.data(),points.size()},{0,0},state->drawn(font),paint);
	state->settle(font,alpha);
	return alpha;
}

}
