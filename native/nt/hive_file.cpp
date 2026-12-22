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
