#include "expression_tidy.h"

#include <algorithm>
#include <map>

namespace raven::shader {
namespace {

constexpr uint32_t output = 4, temporary = 7, move = 0x100;

// A place in a table of numbers, which one in another table may move.
struct Place {
	bool moved = false;
	uint32_t by_table = 0, by = 0, table = 0, at = 0;
};

// The last place is the one that is written.
struct Instruction {
	uint32_t operation = 0;
	std::vector<Place> places;
	bool needed = false;
};

std::vector<Instruction> read(const std::vector<uint32_t> &code)
{
	std::vector<Instruction> all;
	for (size_t at = 0; at < code.size();) {
		Instruction one{code[at], std::vector<Place>(code[at + 1] + 1)};
		at += 2;
		for (auto &place : one.places) {
			place.moved = code[at++];
			if (place.moved) {
				place.by_table = code[at++];
				place.by = code[at++];
			}
			place.table = code[at++];
			place.at = code[at++];
		}
		all.push_back(std::move(one));
	}
	return all;
}

// Instructions of two operands say that the first is one number for every lane, which it always is for a single lane; Windows refuses some
// that do not. Comparisons of whole numbers go without, because Windows answers the opposite for those that say it.
bool says_one_for_all(uint32_t operation)
{
	constexpr uint32_t two_operands = 0x200, first_comparison = 0x210, last_comparison = 0x215;
	return (operation & 0x700) == two_operands && (operation < first_comparison || operation > last_comparison);
}

std::vector<uint32_t> write(const std::vector<Instruction> &all)
{
	std::vector<uint32_t> code;
	for (const auto &one : all) {
		code.push_back(one.operation | (says_one_for_all(one.operation >> 20) ? 1u << 31 : 0));
		code.push_back(uint32_t(one.places.size() - 1));
		for (const auto &place : one.places) {
			code.push_back(place.moved);
			if (place.moved)
				code.insert(code.end(), {place.by_table, place.by});
			code.insert(code.end(), {place.table, place.at});
		}
	}
	return code;
}

// Calls with every temporary the instruction reads.
template <class Visit> void each_read(Instruction &one, Visit visit)
{
	for (size_t i = 0; i + 1 < one.places.size(); ++i) {
		Place &place = one.places[i];
		if (place.moved && place.by_table == temporary)
			visit(place.by);
		if (place.table == temporary)
			visit(place.at);
	}
}

// Every temporary is written once, so an instruction counts when a later one that counts reads it.
void drop_unneeded(std::vector<Instruction> &all)
{
	std::map<uint32_t, bool> read;
	for (auto one = all.rbegin(); one != all.rend(); ++one) {
		const Place &to = one->places.back();
		one->needed = to.table != temporary || read.contains(to.at);
		if (one->needed)
			each_read(*one, [&](uint32_t &at) { read[at] = true; });
	}
	std::erase_if(all, [](const Instruction &one) { return !one.needed; });
}
