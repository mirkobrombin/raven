#include "d3dbc.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdlib>
#include <optional>

namespace raven::shader::d3dbc {

namespace {

struct Problem {
	uint32_t line;
	std::string message;
};

// Registers by the name programs write them with. The number is set for registers without one in their name.
struct RegisterName {
	const char *name;
	uint32_t type;
	std::optional<uint32_t> number;
};

constexpr RegisterName registers[] = {{"oDepth", 9, 0}, {"vFace", 17, 1}, {"vPos", 17, 0}, {"oPos", 4, 0}, {"oFog", 4, 1}, {"oPts", 4, 2},
	{"oD", 5, {}}, {"oT", 6, {}}, {"oC", 8, {}}, {"aL", 15, 0}, {"r", 0, {}}, {"v", 1, {}}, {"c", 2, {}}, {"a", 3, {}}, {"t", 3, {}},
	{"o", 6, {}}, {"i", 7, {}}, {"s", 10, {}}, {"b", 14, {}}, {"l", 18, {}}, {"p", 19, {}}};

constexpr uint32_t address_register = 3, loop_register = 15;
constexpr uint32_t full_mask = 15, same_order = 0xe4;

std::string lower(std::string text)
{
	for (auto &c : text)
		c = char(std::tolower(uint8_t(c)));
	return text;
}

uint32_t register_token(uint32_t type, uint32_t number)
{
	return 0x80000000u | (number & 0x7ff) | (type & 7) << 28 | (type & 0x18) << 8;
}

class Assembler {
public:
	explicit Assembler(const std::vector<Token> &tokens) : tokens(tokens) {}

	std::vector<uint32_t> run()
	{
		version();
		while (skip_comments(), more())
			statement();
		out.push_back(0xffff);
		return std::move(out);
	}

private:
	const std::vector<Token> &tokens;
	size_t at = 0;
	std::vector<uint32_t> out;
	bool pixel = false;
	uint32_t major = 0, minor = 0;

	bool more() const { return at < tokens.size() && tokens[at].kind != TokenKind::end; }
	uint32_t line() const { return tokens.empty() ? 1 : tokens[std::min(at, tokens.size() - 1)].line; }
	[[noreturn]] void fail(const std::string &message) const { throw Problem{line(), message}; }
	[[noreturn]] void unexpected() const { fail("syntax error : unexpected " + (more() ? "'" + tokens[at].text + "'" : std::string("end of file"))); }

	// A semicolon starts a comment that lasts for its line.
	void skip_comments()
	{
		while (more() && tokens[at].text == ";")
			for (const uint32_t own = tokens[at].line; more() && tokens[at].line == own;)
				++at;
	}

	bool is(const char *text)
	{
		skip_comments();
		return more() && tokens[at].kind == TokenKind::punct && tokens[at].text == text;
	}

	bool take(const char *text)
	{
		const bool found = is(text);
		at += found;
		return found;
	}

	void need(const char *text)
	{
		if (!take(text))
			unexpected();
	}

	std::string word()
	{
		skip_comments();
		if (!more() || tokens[at].kind != TokenKind::identifier)
			unexpected();
		return tokens[at++].text;
	}

	// vs_1_1, ps_2_x, or the older vs.1.1, which the lexer reads as a name and numbers.
	void version()
	{
		skip_comments();
		std::string text = more() ? lower(tokens[at++].text) : "";
		if ((text == "vs" || text == "ps") && more())
			text += lower(tokens[at++].text);
		std::replace(text.begin(), text.end(), '.', '_');
		if (text.size() < 6 || (!text.starts_with("vs_") && !text.starts_with("ps_")) || !std::isdigit(uint8_t(text[3])) || text[4] != '_')
			throw Problem{line(), "a program starts with its version, such as vs_1_1"};
		pixel = text[0] == 'p';
		major = uint32_t(text[3] - '0');
		const std::string rest = text.substr(5);
		minor = rest == "x" || rest == "a" || rest == "b" ? 1 : rest == "sw" ? 0xff : uint32_t(std::strtoul(rest.c_str(), nullptr, 10));
		if (major < 1 || major > 3 || (minor > 4 && minor != 0xff))
			throw Problem{line(), "unknown program version '" + text + "'"};
		out.push_back((pixel ? 0xffff0000u : 0xfffe0000u) | major << 8 | minor);
	}

	static std::optional<uint32_t> component(char letter)
	{
		const auto place = std::string("xyzwrgba").find(char(std::tolower(uint8_t(letter))));
		return place == std::string::npos ? std::nullopt : std::optional<uint32_t>(uint32_t(place & 3));
	}

	// A register by name; what follows its number, such as _bx2, is left in `suffix`.
	bool read_register(const std::string &text, uint32_t &type, uint32_t &number, std::string &suffix) const
	{
		const std::string wanted = lower(text);
		for (const auto &one : registers) {
			const std::string name = lower(one.name);
			if (!wanted.starts_with(name))
				continue;
			size_t end = name.size();
			while (end < wanted.size() && std::isdigit(uint8_t(wanted[end])))
				++end;
			const bool numbered = end > name.size();
			if (end < wanted.size() && wanted[end] != '_')
				continue;
			// The array form c[5] leaves the number to what stands in the brackets.
			if (one.number && numbered)
				continue;
			type = one.type;
			number = numbered ? uint32_t(std::strtoul(wanted.c_str() + name.size(), nullptr, 10)) : one.number.value_or(0);
			suffix = wanted.substr(end);
			return true;
		}
		return false;
	}

	// [a0.x + 3], [aL], [3]: adds the numbers and answers the token of the register, if one stands there.
	std::optional<uint32_t> index(uint32_t &number)
	{
		std::optional<uint32_t> relative;
		if (!take("["))
			return relative;
		do {
			skip_comments();
			if (more() && tokens[at].kind == TokenKind::integer) {
				number += uint32_t(tokens[at++].number);
				continue;
			}
			uint32_t type = 0, own = 0;
			std::string suffix;
			if (!read_register(word(), type, own, suffix) || !suffix.empty() || (type != address_register && type != loop_register) || relative)
				fail("an index is made of a0, aL and numbers");
			uint32_t swizzle = same_order;
			if (take(".")) {
				const std::string part = word();
				const auto which = component(part[0]);
				if (part.size() != 1 || !which)
					fail("an index takes one component");
				swizzle = *which * 0x55;
			} else if (type == address_register)
				swizzle = 0;
			relative = register_token(type, own) | swizzle << 16;
		} while (take("+"));
		need("]");
		return relative;
	}

	// Constants past 2047 are registers of three more kinds.
	static void split_constants(uint32_t &type, uint32_t &number)
	{
		if (type != 2 || number < 2048)
			return;
		type = 10 + std::min<uint32_t>(number / 2048, 3);
		number &= 0x7ff;
	}

	void destination(uint32_t modifiers, std::optional<uint32_t> predicate = {})
	{
		uint32_t type = 0, number = 0, mask = 0;
		std::string suffix;
		if (!read_register(word(), type, number, suffix) || !suffix.empty()) {
			--at;
			fail("'" + tokens[at].text + "' is not a register");
		}
		const auto relative = index(number);
		if (take(".")) {
			const std::string part = word();
			for (const char letter : part) {
				const auto which = component(letter);
				if (!which || mask >> *which)
					fail("'" + part + "' is not a write mask");
				mask |= 1u << *which;
			}
		} else
			mask = full_mask;
		split_constants(type, number);
		out.push_back(register_token(type, number) | mask << 16 | modifiers | (relative ? 1u << 13 : 0));
		if (relative && major >= 2)
			out.push_back(*relative);
		if (predicate)
			out.push_back(*predicate);
	}

	static std::optional<uint32_t> source_modifier(const std::string &suffix)
	{
		static constexpr std::pair<const char *, uint32_t> names[] = {{"", 0}, {"_bias", 2}, {"_bx2", 4}, {"_x2", 7}, {"_dz", 9}, {"_db", 9},
			{"_dw", 10}, {"_da", 10}, {"_abs", 11}};
		for (const auto &[name, value] : names)
			if (suffix == name)
				return value;
		return std::nullopt;
	}

	uint32_t swizzle()
	{
		const std::string part = word();
		uint32_t value = 0, last = 0;
		if (part.size() > 4)
			fail("'" + part + "' is not a swizzle");
		for (uint32_t i = 0; i < 4; ++i) {
			if (i < part.size()) {
				const auto which = component(part[i]);
				if (!which)
					fail("'" + part + "' is not a swizzle");
				last = *which;
			}
			value |= last << (2 * i);
		}
		return value;
	}

	// A source, with its modifier before or after the swizzle; `relative` is the register that indexes it.
	uint32_t source_token(std::optional<uint32_t> &relative)
	{
		bool negated = false, complemented = false, inverted = false, absolute = false;
		skip_comments();
		if (take("-"))
			negated = true;
		else if (take("!"))
			inverted = true;
		else if (more() && tokens[at].kind == TokenKind::integer && tokens[at].number == 1) {
			++at;
			need("-");
			complemented = true;
		}
		absolute = take("|");
		uint32_t type = 0, number = 0, order = same_order;
		std::string suffix;
		if (!read_register(word(), type, number, suffix)) {
			--at;
			fail("'" + tokens[at].text + "' is not a register");
		}
		relative = index(number);
		if (take(".")) {
			skip_comments();
			const std::string part = more() ? tokens[at].text : "";
			const size_t under = part.find('_');
			if (under != std::string::npos) {
				// r0.x_bx2 is one name to the lexer.
				if (!suffix.empty())
					fail("'" + part + "' is not a swizzle");
				suffix = lower(part.substr(under));
				Token own = tokens[at];
				own.text = part.substr(0, under);
				const std::vector<Token> single{own};
				order = Assembler(single).swizzle();
				++at;
			} else
				order = swizzle();
		}
		if (absolute)
			need("|");
		auto modifier = source_modifier(suffix);
		if (!modifier || (absolute && *modifier))
			fail("'" + suffix + "' is not a source modifier");
		if (absolute)
			modifier = 11;
		if (complemented)
			modifier = 6;
		else if (inverted)
			modifier = 13;
		else if (negated) {
			// The negated forms follow the plain ones.
			if (*modifier == 9 || *modifier == 10)
				fail("a divided source cannot be negated");
			*modifier += 1;
		}
		split_constants(type, number);
		return register_token(type, number) | order << 16 | *modifier << 24 | (relative ? 1u << 13 : 0);
	}

	void source()
	{
		std::optional<uint32_t> relative;
		const uint32_t token = source_token(relative);
		out.push_back(token);
		if (relative && major >= 2)
			out.push_back(*relative);
	}

	double number()
	{
		skip_comments();
		const bool negated = take("-");
		if (!negated)
			take("+");
		if (!more() || (tokens[at].kind != TokenKind::integer && tokens[at].kind != TokenKind::floating))
			unexpected();
		const double value = tokens[at++].number;
		return negated ? -value : value;
	}

	// def c0, 1, 2, 3, 4 and its forms for integers and booleans.
	void definition(uint32_t opcode, uint32_t type, int count)
	{
		const size_t start = out.size();
		uint32_t own = 0, index_number = 0;
		std::string suffix;
		out.push_back(opcode);
		if (!read_register(word(), own, index_number, suffix) || own != type || !suffix.empty())
			fail("a definition takes a constant register");
		split_constants(own, index_number);
		out.push_back(register_token(own, index_number) | full_mask << 16);
		for (int i = 0; i < count; ++i) {
			need(",");
			skip_comments();
			if (count == 1) {
				const std::string value = more() ? lower(tokens[at].text) : "";
				if (value != "true" && value != "false" && value != "1" && value != "0")
					unexpected();
				out.push_back(value == "true" || value == "1");
				++at;
			} else if (type == 2)
				out.push_back(std::bit_cast<uint32_t>(float(number())));
			else
				out.push_back(uint32_t(int32_t(number())));
		}
		finish(start);
	}

	// dcl_texcoord2_centroid_pp v0.xy, dcl_2d s0, dcl t0
	void declaration(const std::vector<std::string> &parts, uint32_t modifiers)
	{
		static constexpr std::pair<const char *, uint32_t> textures[] = {{"2d", 2}, {"cube", 3}, {"volume", 4}};
		const size_t start = out.size();
		uint32_t kind = 0x80000000u;
		for (const auto &part : parts) {
			bool known = false;
			for (const auto &[name, value] : textures)
				if (part == name) {
					kind |= value << 27;
					known = true;
				}
			size_t digits = part.size();
			while (digits && std::isdigit(uint8_t(part[digits - 1])))
				--digits;
			const auto &names = usages();
			const auto found = std::find(names.begin(), names.end(), part.substr(0, digits));
			if (!known && found != names.end()) {
				kind |= uint32_t(found - names.begin()) | uint32_t(std::strtoul(part.c_str() + digits, nullptr, 10) & 15) << 16;
				known = true;
			}
			if (!known)
				fail("'" + part + "' cannot be declared");
		}
		out.push_back(31);
		out.push_back(kind);
		destination(modifiers);
		finish(start);
	}

	// Shader model 2 and later say how many words follow the instruction's own.
	void finish(size_t start)
	{
		if (major >= 2)
			out[start] |= uint32_t(out.size() - start - 1) << 24;
	}

	static std::vector<std::string> split(const std::string &text)
	{
		std::vector<std::string> parts;
		size_t start = 0;
		for (size_t end; (end = text.find('_', start)) != std::string::npos; start = end + 1)
			parts.push_back(text.substr(start, end - start));
		parts.push_back(text.substr(start));
		return parts;
	}

	// The opcode a name without its modifiers stands for in this version, or nothing.
	std::optional<uint32_t> opcode_of(const std::string &name) const
	{
		if (name == "tex")
			return 66;
		if (name == "texldp" || name == "texldb")
			return 66 | (name == "texldp" ? 1u : 2u) << 16;
		if (name == "texcrd" || name == "texcoord")
			return 64;
		if (name == "breakp")
			return 96;
		for (const auto &[number, about] : opcodes())
			if (name == about.name)
				return number;
		return std::nullopt;
	}

	void statement()
	{
		uint32_t flags = 0, modifiers = 0;
		std::optional<uint32_t> predicate;
		if (take("+"))
			flags |= 1u << 30;
		if (take("(")) {
			std::optional<uint32_t> relative;
			predicate = source_token(relative);
			need(")");
			flags |= 1u << 28;
		}
		const uint32_t own_line = line();
		const std::string whole = lower(word());
		auto parts = split(whole);
		const std::string name = parts[0];
		parts.erase(parts.begin());
		if (name == "def")
			return definition(81, 2, 4);
		if (name == "defi")
			return definition(48, 7, 4);
		if (name == "defb")
			return definition(47, 14, 1);
		if (name == "phase") {
			out.push_back(0xfffd);
			return;
		}
		// What the destination does with the result, and how a comparison compares.
		uint32_t compares = 0;
		std::erase_if(parts, [&](const std::string &part) {
			static constexpr std::pair<const char *, uint32_t> results[] = {{"sat", 1u << 20}, {"pp", 2u << 20}, {"centroid", 4u << 20},
				{"x2", 1u << 24}, {"x4", 2u << 24}, {"x8", 3u << 24}, {"d8", 13u << 24}, {"d4", 14u << 24}, {"d2", 15u << 24}};
			static constexpr const char *orders[] = {"", "gt", "eq", "ge", "lt", "ne", "le"};
			for (const auto &[text, value] : results)
				if (part == text) {
					modifiers |= value;
					return true;
				}
			for (uint32_t i = 1; i < 7; ++i)
				if (part == orders[i]) {
					compares = i;
					return true;
				}
			return false;
		});
		if (name == "dcl")
			return declaration(parts, modifiers);
		auto opcode = opcode_of(name);
		if (!opcode || !parts.empty())
			throw Problem{own_line, "'" + whole + "' is not an instruction"};
		if (name == "if")
			*opcode = compares ? 41 : 40;
		else if (name == "break")
			*opcode = compares ? 45 : is_register_next() ? 96 : 44;
		if (compares && *opcode != 41 && *opcode != 45 && *opcode != 94)
			throw Problem{own_line, "'" + name + "' does not compare"};
		const auto about = opcodes().at(*opcode & 0xffff);
		uint32_t dests = about.dests, sources = about.sources;
		const size_t start = out.size();
		out.push_back(*opcode | compares << 16 | flags);
		if ((*opcode & 0xffff) == 66 && major == 1)
			sources = minor >= 4 ? 1 : 0;
		else if ((*opcode & 0xffff) == 64)
			sources = major == 1 && minor >= 4 ? 1 : 0;
		else if ((*opcode & 0xffff) == 37 && major >= 3)
			sources = 1;
		for (uint32_t i = 0; i < dests + sources; ++i) {
			if (i)
				need(",");
			if (i < dests)
				destination(modifiers, predicate);
			else
				source();
		}
		finish(start);
	}

	// "break p0.x" ends a loop by the predicate; a name on another line is the next instruction.
	bool is_register_next()
	{
		return more() && at && tokens[at].line == tokens[at - 1].line && tokens[at].text != ";";
	}
};

}

Assembled assemble(const std::vector<Token> &tokens)
{
	Assembled result;
	try {
		result.tokens = Assembler(tokens).run();
	} catch (const Problem &problem) {
		result.line = problem.line;
		result.error = problem.message;
	}
	return result;
}

}
