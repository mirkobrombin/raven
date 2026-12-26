#include "nls.h"
#include "nls-cp1252.h"
#include "nls-sbcs.h"
#include "nls-dbcs.h"
#include "text.h"
#include "text_tables.h"

#include <algorithm>
#include <stdexcept>

namespace raven {

namespace {

struct SingleByteText {
	uint32_t id;
	const char *name;
	char16_t characters[257];
};
#include "single_byte_pages.inc"

// The tables of a page known by its characters alone: a character it has goes to its first byte and no other fits.
struct BuiltPage {
	std::array<uint16_t,256> bytes;
	std::vector<std::array<uint16_t,2>> best_fit;
	NativeSingleBytePage page;
};

const std::vector<BuiltPage> &built_pages()
{
	static const std::vector<BuiltPage> pages=[] {
		std::vector<BuiltPage> made(std::size(single_byte_texts));
		for (size_t index=0;index<made.size();++index) {
			auto &item=made[index];
			for (unsigned byte=0;byte<256;++byte) {
				item.bytes[byte]=single_byte_texts[index].characters[byte];
				item.best_fit.push_back({item.bytes[byte],uint16_t(byte)});
			}
			std::sort(item.best_fit.begin(),item.best_fit.end());
			item.best_fit.erase(std::unique(item.best_fit.begin(),item.best_fit.end(),[](const auto &one,const auto &other) { return one[0]==other[0]; }),
				item.best_fit.end());
			const auto mark=std::find(item.bytes.begin(),item.bytes.end(),uint16_t('?'));
			item.page={single_byte_texts[index].id,item.bytes.data(),item.best_fit.data(),item.best_fit.size(),uint8_t(mark-item.bytes.begin())};
		}
		return made;
	}();
	return pages;
}

}

const std::vector<NativeCodePage> &native_code_pages()
{
	static const std::vector<NativeCodePage> pages=[] {
		std::vector<NativeCodePage> all{{437,1,"OEM - United States"},{850,1,"OEM - Multilingual Latin I"},{932,2,"ANSI/OEM - Japanese Shift-JIS"},
			{936,2,"ANSI/OEM - Simplified Chinese GBK"},{949,2,"ANSI/OEM - Korean"},{950,2,"ANSI/OEM - Traditional Chinese Big5"},{1250,1,"ANSI - Central Europe"},
			{1251,1,"ANSI - Cyrillic"},{1252,1,"ANSI - Latin I"},{1253,1,"ANSI - Greek"},{1254,1,"ANSI - Turkish"},{1255,1,"ANSI - Hebrew"},{1256,1,"ANSI - Arabic"},
			{1257,1,"ANSI - Baltic"},{1258,1,"ANSI/OEM - Viet Nam"},{20127,1,"US-ASCII"},{28591,1,"ISO 8859-1 Latin I"},{65001,4,"UTF-8"}};
		for (const auto &text : single_byte_texts) all.push_back({text.id,1,text.name});
		std::sort(all.begin(),all.end(),[](const auto &one,const auto &other) { return one.id<other.id; });
		return all;
	}();
	return pages;
}

const NativeSingleBytePage *native_single_byte_page(uint32_t code_page)
{
	for (const auto &page : native_single_byte_pages)
		if (page.id==code_page) return &page;
	if (code_page==0 || code_page==1252 || code_page==65001) return nullptr;
	for (const auto &item : built_pages())
		if (item.page.id==code_page) return &item.page;
	return nullptr;
}

std::u16string decode_single_byte(const NativeSingleBytePage &page,std::string_view text)
{
	std::u16string result;
	result.reserve(text.size());
	for (const auto byte : text) result.push_back(char16_t(page.bytes[static_cast<unsigned char>(byte)]));
	return result;
}

// What a character fits when the page lacks it. The question mark stands for whatever fits nothing, so it is no fit.
static int fitting_bytes(uint32_t code_page,char16_t character,int listed,uint8_t mark)
{
	const int fit=windows_best_fit(code_page,character);
	const int bytes=fit>=0 ? fit : listed;
	return bytes==mark ? -1 : bytes;
}

int encode_single_byte(const NativeSingleBytePage &page,char16_t character,bool exact)
{
	const auto end=page.best_fit+page.best_fit_count;
	const auto found=std::lower_bound(page.best_fit,end,uint16_t(character),
		[](const std::array<uint16_t,2> &entry,uint16_t value) { return entry[0]<value; });
	const int byte=found==end || (*found)[0]!=character ? -1 : (*found)[1];
	// A best fit is a byte that reads back as another character.
	if (byte>=0 && page.bytes[byte]==character) return byte;
	return exact ? -1 : fitting_bytes(page.id,character,byte,page.default_byte);
}

const NativeDoubleBytePage *native_double_byte_page(uint32_t code_page)
{
	for (const auto &page : native_double_byte_pages)
		if (page.id==code_page) return &page;
	return nullptr;
}

std::u16string decode_double_byte(const NativeDoubleBytePage &page,std::string_view text,size_t *valid)
{
	if (valid) *valid=std::u16string::npos;
	const auto refuse=[&](size_t written) { if (valid && *valid==std::u16string::npos) *valid=written; };
	std::u16string result;
	result.reserve(text.size());
	for (size_t at=0;at<text.size();++at) {
		const auto byte=static_cast<unsigned char>(text[at]);
		const auto slot=page.slots[byte];
		if (!slot) {
			// The bytes the page has no character for are of private use, and not valid either.
			const auto character=char16_t(page.bytes[byte]);
			result.push_back(character);
			if (character>=0xe000 && character<0xf900) refuse(result.size());
			continue;
		}
		// A lead byte takes the byte after it as its trail, whatever that byte is.
		const bool alone=at+1==text.size();
		auto character=!alone ? page.pairs[(slot-1)*256U+static_cast<unsigned char>(text[at+1])] : uint16_t(0);
		if (!alone) ++at;
		// The page's tables also hold the default character where a lead byte has no character at all.
		if (character==page.default_wide && encode_double_byte(page,char16_t(character),true)!=(byte<<8 | static_cast<unsigned char>(text[at]))) character=0;
		result.push_back(char16_t(character ? character : page.default_wide));
		// A lead byte that ends the text is refused before anything is written for it.
		if (!character) refuse(result.size()-alone);
	}
	return result;
}

int encode_double_byte(const NativeDoubleBytePage &page,char16_t character,bool exact)
{
	const auto end=page.best_fit+page.best_fit_count;
	const auto found=std::lower_bound(page.best_fit,end,uint16_t(character),
		[](const std::array<uint16_t,2> &entry,uint16_t value) { return entry[0]<value; });
	const int bytes=found==end || (*found)[0]!=character ? -1 : (*found)[1];
	if (bytes>=0 && (bytes>0xff ? page.pairs[(page.slots[bytes>>8]-1)*256U+(bytes & 0xff)] : page.bytes[bytes])==character) return bytes;
	return exact ? -1 : fitting_bytes(page.id,character,bytes,'?');
}

int encode_latin(uint32_t code_page,char16_t character,bool exact)
{
	if (character<0x80 || (character<0x100 && code_page==28591)) return character;
	if (code_page==1252) {
		if (character>=0xa0 && character<0x100) return character;
		// The bytes from 80 to 9f are of other characters, and the five that are of none stand for themselves.
		for (unsigned byte=0x80;byte<0xa0;++byte)
			if (native_mb1252[byte]==character) return int(byte);
	}
	return exact ? -1 : windows_best_fit(code_page,character);
}

std::string encode_ansi(std::u16string_view text,uint32_t code_page)
{
	std::string result;
	result.reserve(text.size());
	if (const auto *page=native_single_byte_page(code_page)) {
		for (const auto character : text) {
			const auto byte=encode_single_byte(*page,character,false);
			result.push_back(static_cast<char>(byte<0 ? page->default_byte : byte));
		}
		return result;
	}
	if (const auto *page=native_double_byte_page(code_page)) {
		for (const auto character : text) {
			const auto bytes=encode_double_byte(*page,character,false);
			if (bytes<0) result.push_back(static_cast<char>(page->default_byte));
			else if (bytes>0xff) { result.push_back(static_cast<char>(bytes>>8));result.push_back(static_cast<char>(bytes)); }
			else result.push_back(static_cast<char>(bytes));
		}
		return result;
	}
	if (code_page==65001) return to_utf8(text);
	if (code_page!=1252) throw std::runtime_error("unsupported native ANSI code page");
	for (const auto character : text) {
		const auto byte=encode_latin(code_page,character,false);
		result.push_back(byte<0 ? '?' : static_cast<char>(byte));
	}
	return result;
}

}
