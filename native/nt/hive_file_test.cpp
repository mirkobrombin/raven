#include "hive_file.h"
#include "registry.h"

#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace raven;

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

static bool same(const HiveKey &first, const HiveKey &second)
{
	if (first.name != second.name || first.values.size() != second.values.size() || first.keys.size() != second.keys.size())
		return false;
	for (size_t index = 0; index < first.values.size(); ++index)
		if (first.values[index].name != second.values[index].name || first.values[index].type != second.values[index].type || first.values[index].data != second.values[index].data)
			return false;
	for (size_t index = 0; index < first.keys.size(); ++index)
		if (!same(first.keys[index], second.keys[index]))
			return false;
	return true;
}

int main()
{
	try {
		HiveKey root{u"Program", {{u"", 1, {'a', 0, 0, 0}}, {u"Count", 4, {1, 2, 3, 4}}, {u"\u0416", 3, std::vector<uint8_t>(20000, 7)}, {u"Empty", 3, {}}}, {}};
		// More keys than one list takes, in the order of their names.
		for (int index = 0; index < 1200; ++index) {
			const auto digits = std::to_string(10000 + index);
			root.keys.push_back({u"Key" + std::u16string(digits.begin(), digits.end()), {{u"Number", 4, {uint8_t(index), uint8_t(index >> 8), 0, 0}}}, {}});
		}
		root.keys[7].keys.push_back({u"Below \u0416", {}, {}});
		const auto file = hive_image(root);
		check(file.size() % 4096 == 0 && !std::memcmp(file.data(), "regf", 4) && !std::memcmp(file.data() + 4096, "hbin", 4), "the file has no hive header");
		uint32_t sum = 0, word = 0;
		for (size_t at = 0; at < 512; at += 4) {
			std::memcpy(&word, file.data() + at, 4);
			sum ^= word;
		}
		check(!sum, "the header does not sum up");
		// Cells fill the bin without a gap, each a multiple of eight bytes.
		for (size_t at = 4096 + 32; at < file.size();) {
			int32_t size = 0;
			std::memcpy(&size, file.data() + at, 4);
			check(size && size % 8 == 0, "a cell has no size");
			at += size_t(size < 0 ? -size : size);
			check(at <= file.size(), "a cell leaves the file");
		}
		const auto read = parse_hive(file);
		check(read && same(*read, root), "the file does not hold the branch it was made from");
		// A file cut short or changed is refused or read, never followed out of its bounds.
		check(!parse_hive(std::span(file).first(4096)) && !parse_hive({}), "a file without keys was taken");
		for (size_t at = 4096 + 32; at < 4096 + 4096; at += 3) {
			auto damaged = file;
			damaged[at] ^= 0x5a;
			(void)parse_hive(damaged);
		}

		NativeRegistry registry;
		uint64_t from = 0, to = 0;
		uint32_t disposition = 0;
		check(!registry.create(0x80000001, u"Source", from, disposition) && !write_branch(registry, from, root), "the branch was not written");
		check(!registry.create(from, u"Key10003\\Copy", to, disposition), "no place for the copy");
		check(!write_branch(registry, to, read_branch(registry, from)), "the branch was not copied");
		auto copy = read_branch(registry, to);
		check(copy.keys.size() == 1200 && copy.values.size() == 4 && copy.keys[7].keys.size() == 1, "the copy lacks what the branch holds");
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
	return 0;
}
