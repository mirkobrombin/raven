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

// A temporary that only a move to a result reads is that result.
void write_results_at_once(std::vector<Instruction> &all)
{
	std::map<uint32_t, uint32_t> reads;
	std::map<uint32_t, Instruction *> makers;
	for (auto &one : all) {
		each_read(one, [&](uint32_t &at) { ++reads[at]; });
		if (one.places.back().table == temporary)
			makers[one.places.back().at] = &one;
	}
	for (auto &one : all) {
		const Place &from = one.places.front();
		if (one.operation >> 20 != move || one.places.back().table != output || from.moved || from.table != temporary || reads[from.at] != 1)
			continue;
		makers.at(from.at)->places.back() = one.places.back();
		one.needed = false;
	}
	std::erase_if(all, [](const Instruction &one) { return !one.needed; });
}

// A place is free again after the last instruction that reads it.
void share_temporaries(std::vector<Instruction> &all)
{
	std::map<uint32_t, size_t> last;
	std::map<uint32_t, uint32_t> given;
	std::vector<bool> taken;
	for (size_t i = 0; i < all.size(); ++i)
		each_read(all[i], [&](uint32_t &at) { last[at] = i; });
	for (size_t i = 0; i < all.size(); ++i) {
		std::vector<uint32_t> done;
		each_read(all[i], [&](uint32_t &at) {
			if (last.at(at) == i)
				done.push_back(given.at(at));
			at = given.at(at);
		});
		Place &to = all[i].places.back();
		if (to.table == temporary) {
			const auto free = std::find(taken.begin(), taken.end(), false);
			const auto place = uint32_t(free - taken.begin());
			if (free == taken.end())
				taken.push_back(true);
			else
				*free = true;
			given[to.at] = place;
			to.at = place;
		}
		for (const uint32_t place : done)
			taken[place] = false;
	}
}

}

uint32_t tidy_expression(std::vector<uint32_t> &code)
{
	std::vector<Instruction> all = read(code);
	drop_unneeded(all);
	write_results_at_once(all);
	share_temporaries(all);
	code = write(all);
	return uint32_t(all.size());
}

}
