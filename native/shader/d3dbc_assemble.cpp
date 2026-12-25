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
