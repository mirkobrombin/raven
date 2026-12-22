#include "hive_file.h"
#include "registry.h"
#include "text.h"

#include <algorithm>
#include <cstring>

namespace raven {

namespace {

constexpr size_t base_block = 4096, bin_header = 32;
constexpr uint32_t none = UINT32_MAX, resident = 0x80000000;
// The most a level of the tree and the whole file may hold, against files that lead round in circles.
constexpr size_t deepest = 512, most_keys = 4000000;

std::u16string upper(std::u16string text)
{
	for (auto &character : text)
		if (character >= u'a' && character <= u'z')
			character = char16_t(character - 32);
	return text;
}

// A name of Latin-1 characters takes one byte for each, any other two.
bool narrow(std::u16string_view name)
{
	return std::all_of(name.begin(), name.end(), [](char16_t character) { return character < 0x100; });
}

std::vector<uint8_t> name_bytes(std::u16string_view name)
{
	if (narrow(name))
		return {name.begin(), name.end()};
	std::vector<uint8_t> bytes(name.size() * 2);
	std::memcpy(bytes.data(), name.data(), bytes.size());
	return bytes;
}

class Writer {
public:
	Writer() : bytes(bin_header) {}

	std::vector<uint8_t> file(const HiveKey &root)
	{
		// One descriptor serves every key: the administrators own them, and no list limits their use.
		const std::vector<uint8_t> administrators{1, 2, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0, 0x20, 2, 0, 0};
		std::vector<uint8_t> descriptor(20);
		descriptor[0] = 1;
		descriptor[3] = 0x80;
		descriptor[2] = 4;
		descriptor[4] = descriptor[8] = 20;
		descriptor.insert(descriptor.end(), administrators.begin(), administrators.end());
		security = cell(20 + descriptor.size());
		text(security, "sk");
		put32(security + 4, security);
		put32(security + 8, security);
		put32(security + 16, uint32_t(descriptor.size()));
		std::memcpy(at(security + 20), descriptor.data(), descriptor.size());
		const uint32_t first = key(root, none);
		put32(security + 12, keys);
		// What is left of the bin is one free cell, whose size counts upwards.
		const size_t used = bytes.size();
		bytes.resize((used + 4095) / 4096 * 4096);
		if (bytes.size() > used)
			put32(uint32_t(used) - 4, uint32_t(bytes.size() - used));
		std::memcpy(bytes.data(), "hbin", 4);
		const uint32_t size = uint32_t(bytes.size());
		std::memcpy(bytes.data() + 8, &size, 4);

		std::vector<uint8_t> image(base_block);
		const auto word = [&image](size_t offset, uint32_t value) { std::memcpy(image.data() + offset, &value, 4); };
		std::memcpy(image.data(), "regf", 4);
		word(4, 1);
		word(8, 1);
		word(20, 1);
		word(24, 3);
		word(32, 1);
		word(36, first);
		word(40, size);
		word(44, 1);
		uint32_t sum = 0;
		for (size_t offset = 0; offset < 508; offset += 4) {
			uint32_t value;
			std::memcpy(&value, image.data() + offset, 4);
			sum ^= value;
		}
		word(508, sum == 0 ? 1 : sum == UINT32_MAX ? UINT32_MAX - 1 : sum);
		image.insert(image.end(), bytes.begin(), bytes.end());
		return image;
	}

private:
	// A cell in use: its offset is that of its size, which is negative, and what it holds follows.
	uint32_t cell(size_t size)
	{
		const auto offset = uint32_t(bytes.size());
		bytes.resize(bytes.size() + (size + 4 + 7) / 8 * 8);
		const int32_t whole = -int32_t(bytes.size() - offset);
		std::memcpy(bytes.data() + offset, &whole, 4);
		return offset;
	}
	uint8_t *at(uint32_t offset) { return bytes.data() + offset + 4; }
	void put16(uint32_t offset, uint16_t value) { std::memcpy(at(offset), &value, 2); }
	void put32(uint32_t offset, uint32_t value) { std::memcpy(at(offset), &value, 4); }
	void text(uint32_t offset, const char *signature) { std::memcpy(at(offset), signature, 2); }

	uint32_t value(const HiveKey::Value &entry)
	{
		const auto name = name_bytes(entry.name);
		const auto offset = cell(20 + name.size());
		text(offset, "vk");
		put16(offset + 2, uint16_t(name.size()));
		put32(offset + 12, entry.type);
		put16(offset + 16, narrow(entry.name));
		std::copy(name.begin(), name.end(), at(offset + 20));
		// Up to four bytes stand where the offset of longer data would.
		if (entry.data.size() <= 4) {
			put32(offset + 4, uint32_t(entry.data.size()) | resident);
			std::copy(entry.data.begin(), entry.data.end(), at(offset + 8));
		} else {
			const auto data = cell(entry.data.size());
			std::copy(entry.data.begin(), entry.data.end(), at(data));
			put32(offset + 4, uint32_t(entry.data.size()));
			put32(offset + 8, data);
		}
		return offset;
	}

	uint32_t key(const HiveKey &entry, uint32_t parent)
	{
		const auto name = name_bytes(entry.name);
		const auto offset = cell(76 + name.size());
		++keys;
		text(offset, "nk");
		put16(offset + 2, uint16_t((parent == none ? 0xc : 0) | (narrow(entry.name) ? 0x20 : 0)));
		put32(offset + 16, parent == none ? 0 : parent);
		put32(offset + 20, uint32_t(entry.keys.size()));
		for (const uint32_t field : {28, 32, 40, 48})
			put32(offset + field, none);
		put32(offset + 36, uint32_t(entry.values.size()));
		put32(offset + 44, security);
		put16(offset + 72, uint16_t(name.size()));
		std::copy(name.begin(), name.end(), at(offset + 76));
		size_t longest_key = 0, longest_name = 0, longest_data = 0;
		if (!entry.values.empty()) {
			const auto list = cell(entry.values.size() * 4);
			put32(offset + 40, list);
			for (size_t index = 0; index < entry.values.size(); ++index) {
				longest_name = std::max(longest_name, entry.values[index].name.size() * 2);
				longest_data = std::max(longest_data, entry.values[index].data.size());
				const auto made = value(entry.values[index]);
				put32(list + uint32_t(index) * 4, made);
			}
		}
		if (!entry.keys.empty()) {
			std::vector<const HiveKey *> order;
			for (const auto &child : entry.keys) {
				order.push_back(&child);
				longest_key = std::max(longest_key, child.name.size() * 2);
			}
			std::sort(order.begin(), order.end(), [](const auto *first, const auto *second) { return upper(first->name) < upper(second->name); });
			put32(offset + 28, subkeys(order, offset));
		}
		put32(offset + 52, uint32_t(longest_key));
		put32(offset + 60, uint32_t(longest_name));
		put32(offset + 64, uint32_t(longest_data));
		return offset;
	}

	// The list of a key's subkeys in the order of their names, each with the first four characters of it; a long one is a list of lists.
	uint32_t subkeys(const std::vector<const HiveKey *> &order, uint32_t parent)
	{
		constexpr size_t most = 500;
		std::vector<uint32_t> lists;
		for (size_t start = 0; start < order.size(); start += most) {
			const size_t count = std::min(most, order.size() - start);
			const auto list = cell(4 + count * 8);
			lists.push_back(list);
			text(list, "lf");
			put16(list + 2, uint16_t(count));
			for (size_t index = 0; index < count; ++index) {
				const auto &child = *order[start + index];
				const auto name = name_bytes(child.name);
				if (narrow(child.name))
					std::copy_n(name.begin(), std::min<size_t>(name.size(), 4), at(list + 8 + uint32_t(index) * 8));
				const auto made = key(child, parent);
				put32(list + 4 + uint32_t(index) * 8, made);
			}
		}
		if (lists.size() == 1)
			return lists.front();
		const auto top = cell(4 + lists.size() * 4);
		text(top, "ri");
		put16(top + 2, uint16_t(lists.size()));
		for (size_t index = 0; index < lists.size(); ++index)
			put32(top + 4 + uint32_t(index) * 4, lists[index]);
		return top;
	}

	std::vector<uint8_t> bytes;
	uint32_t security = 0, keys = 0;
};

struct Damaged {};

class Reader {
public:
	explicit Reader(std::span<const uint8_t> file) : file(file) {}

	HiveKey root()
	{
		if (file.size() < base_block + bin_header || std::memcmp(file.data(), "regf", 4) || word<uint32_t>(file, 20) != 1)
			throw Damaged{};
		return key(word<uint32_t>(file, 36), 0);
	}

private:
	template<typename T> static T word(std::span<const uint8_t> bytes, size_t at)
	{
		if (at > bytes.size() || bytes.size() - at < sizeof(T))
			throw Damaged{};
		T value;
		std::memcpy(&value, bytes.data() + at, sizeof(T));
		return value;
	}
	std::span<const uint8_t> cell(uint32_t offset) const
	{
		const auto bins = file.subspan(base_block);
		const int64_t size = -int64_t(word<int32_t>(bins, offset));
		if (size < 8 || size > int64_t(bins.size() - offset))
			throw Damaged{};
		return bins.subspan(offset + 4, size_t(size) - 4);
	}
	static std::span<const uint8_t> part(std::span<const uint8_t> bytes, size_t at, size_t size)
	{
		if (at > bytes.size() || bytes.size() - at < size)
			throw Damaged{};
		return bytes.subspan(at, size);
	}
	static std::u16string name(std::span<const uint8_t> bytes, bool compressed)
	{
		if (compressed)
			return {bytes.begin(), bytes.end()};
		std::u16string text(bytes.size() / 2, 0);
		std::memcpy(text.data(), bytes.data(), text.size() * 2);
		return text;
	}

	HiveKey::Value value(uint32_t offset) const
	{
		const auto entry = cell(offset);
		if (std::memcmp(part(entry, 0, 2).data(), "vk", 2))
			throw Damaged{};
		HiveKey::Value result{name(part(entry, 20, word<uint16_t>(entry, 2)), word<uint16_t>(entry, 16) & 1), word<uint32_t>(entry, 12), {}};
		const uint32_t size = word<uint32_t>(entry, 4), where = word<uint32_t>(entry, 8);
		if (size & resident) {
			const auto data = part(entry, 8, std::min(size & ~resident, 4U));
			result.data.assign(data.begin(), data.end());
			return result;
		}
		if (!size)
			return result;
		const auto data = cell(where);
		if (size <= data.size()) {
			result.data.assign(data.begin(), data.begin() + ptrdiff_t(size));
			return result;
		}
		// Data longer than a cell of the later versions lies in pieces, which a list names.
		constexpr size_t piece = 16344;
		if (std::memcmp(part(data, 0, 2).data(), "db", 2))
			throw Damaged{};
		const auto pieces = cell(word<uint32_t>(data, 4));
		for (uint16_t index = 0; index < word<uint16_t>(data, 2) && result.data.size() < size; ++index) {
			const auto next = cell(word<uint32_t>(pieces, index * 4U));
			const auto taken = part(next, 0, std::min({piece, next.size(), size - result.data.size()}));
			result.data.insert(result.data.end(), taken.begin(), taken.end());
		}
		if (result.data.size() != size)
			throw Damaged{};
		return result;
	}

	void subkeys(uint32_t offset, size_t depth, std::vector<HiveKey> &out)
	{
		const auto list = cell(offset);
		const auto kind = part(list, 0, 2);
		const uint16_t count = word<uint16_t>(list, 2);
		if (depth > deepest)
			throw Damaged{};
		const bool lists = !std::memcmp(kind.data(), "ri", 2);
		const bool hashed = !std::memcmp(kind.data(), "lf", 2) || !std::memcmp(kind.data(), "lh", 2);
		if (!lists && !hashed && std::memcmp(kind.data(), "li", 2))
			throw Damaged{};
		for (uint16_t index = 0; index < count; ++index) {
			const auto next = word<uint32_t>(list, 4 + index * (hashed ? 8U : 4U));
			if (lists)
				subkeys(next, depth + 1, out);
			else
				out.push_back(key(next, depth + 1));
		}
	}

	HiveKey key(uint32_t offset, size_t depth)
	{
		const auto entry = cell(offset);
		if (depth > deepest || ++keys > most_keys || std::memcmp(part(entry, 0, 2).data(), "nk", 2))
			throw Damaged{};
		HiveKey result;
		result.name = name(part(entry, 76, word<uint16_t>(entry, 72)), word<uint16_t>(entry, 2) & 0x20);
		if (word<uint32_t>(entry, 20))
			subkeys(word<uint32_t>(entry, 28), depth, result.keys);
		if (const uint32_t count = word<uint32_t>(entry, 36)) {
			const auto list = cell(word<uint32_t>(entry, 40));
			for (uint32_t index = 0; index < count; ++index)
				result.values.push_back(value(word<uint32_t>(list, size_t(index) * 4)));
		}
		return result;
	}

	const std::span<const uint8_t> file;
	size_t keys = 0;
};

}

std::vector<uint8_t> hive_image(const HiveKey &root)
{
	return Writer().file(root);
}

std::optional<HiveKey> parse_hive(std::span<const uint8_t> file)
{
	try {
		return Reader(file).root();
	} catch (const Damaged &) {
		return std::nullopt;
	}
}

HiveKey read_branch(NativeRegistry &registry, uint64_t key)
{
	HiveKey branch;
	std::u16string name;
	HiveKey::Value value;
	for (uint32_t index = 0; !registry.enum_value(key, index, value.name, value.type, value.data); ++index)
		branch.values.push_back(value);
	for (uint32_t index = 0; !registry.enum_key(key, index, name); ++index) {
		uint64_t child = 0;
		if (registry.open(key, name, child))
			continue;
		branch.keys.push_back(read_branch(registry, child));
		branch.keys.back().name = name;
		registry.close(child);
	}
	return branch;
}

uint32_t write_branch(NativeRegistry &registry, uint64_t key, const HiveKey &branch)
{
	for (const auto &value : branch.values)
		if (const auto failed = registry.set(key, value.name, value.type, value.data))
			return failed;
	for (const auto &child : branch.keys) {
		uint64_t made = 0;
		uint32_t disposition = 0;
		if (const auto failed = registry.create(key, child.name, made, disposition))
			return failed;
		const auto failed = write_branch(registry, made, child);
		registry.close(made);
		if (failed)
			return failed;
	}
	return 0;
}

}
