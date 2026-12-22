#pragma once

#include "kernel_context.h"

#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace raven {

// Structures and what they point at in one block of the program's, as calls give them that hand out memory of their own. Fields are added
// in their order and take the place the compiler of the program gives them.
class RecordBlock {
public:
	explicit RecordBlock(size_t width) : width(width) {}

	RecordBlock &half(uint16_t value) { return field(&value, 2); }
	RecordBlock &number(uint32_t value) { return field(&value, 4); }
	RecordBlock &nothing()
	{
		const uint64_t zero = 0;
		return field(&zero, width);
	}
	// A pointer to bytes, which nothing is written for when there are none.
	RecordBlock &bytes(std::vector<uint8_t> data)
	{
		nothing();
		if (!data.empty())
			links.emplace_back(fixed.size() - width, std::move(data));
		return *this;
	}
	RecordBlock &text(std::u16string_view value)
	{
		std::vector<uint8_t> data((value.size() + 1) * 2);
		std::memcpy(data.data(), value.data(), value.size() * 2);
		return bytes(std::move(data));
	}
	RecordBlock &numbers(std::initializer_list<uint32_t> values)
	{
		for (const auto value : values)
			number(value);
		return *this;
	}
	// The end of a structure of a list.
	void end()
	{
		align(width);
		++structures;
	}
	size_t count() const { return structures; }
	// The address of the block, or 0 when there is no memory for it.
	uint64_t place(ApiCall &call, GuestAllocator &allocator)
	{
		align(8);
		size_t total = fixed.size();
		for (const auto &[at, data] : links)
			total += (data.size() + 7) / 8 * 8;
		const auto block = allocator.allocate(total ? total : 8, true);
		if (!block)
			return 0;
		auto image = fixed;
		for (const auto &[at, data] : links) {
			const uint64_t address = block + image.size();
			std::memcpy(image.data() + at, &address, width);
			image.insert(image.end(), data.begin(), data.end());
			image.resize((image.size() + 7) / 8 * 8);
		}
		call.write(block, image);
		return block;
	}

private:
	void align(size_t size) { fixed.resize((fixed.size() + size - 1) / size * size); }
	RecordBlock &field(const void *value, size_t size)
	{
		align(size);
		fixed.resize(fixed.size() + size);
		std::memcpy(fixed.data() + fixed.size() - size, value, size);
		return *this;
	}

	const size_t width;
	size_t structures = 0;
	std::vector<uint8_t> fixed;
	std::vector<std::pair<size_t, std::vector<uint8_t>>> links;
};

}
