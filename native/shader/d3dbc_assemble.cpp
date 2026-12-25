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
