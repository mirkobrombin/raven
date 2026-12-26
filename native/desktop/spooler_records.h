#pragma once

#include "nt/api.h"
#include "nt/text.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace raven {

// What every printer of a prefix says of itself.
namespace spooler {
constexpr const char *driver_name = "Raven PDF", *port_name = "USB001:", *processor_name = "winprint", *monitor_name = "Local Port";
}

// Records a call fills in the caller's buffer, their fields in order: words, numbers as wide as a pointer, and strings and blocks, which lie
// behind the last record with their address in its field.
class SpoolerRecords {
public:
	SpoolerRecords(ApiCall &call, bool wide) : call(call), wide(wide), width(call.pointer_width()) {}

	SpoolerRecords &number(uint32_t value)
	{
		fields.push_back({4, value, {}});
		return *this;
	}
	SpoolerRecords &pointer(uint64_t value)
	{
		fields.push_back({width, value, {}});
		return *this;
	}
	SpoolerRecords &text(const std::string &value)
	{
		std::vector<uint8_t> bytes;
		if (wide) {
			const auto text = from_utf8(value);
			bytes.resize((text.size() + 1) * 2, 0);
			std::memcpy(bytes.data(), text.data(), text.size() * 2);
		} else {
			const auto text = to_ansi(from_utf8(value), system_ansi_page());
			bytes.assign(text.begin(), text.end());
			bytes.push_back(0);
		}
		return block(std::move(bytes));
	}
	SpoolerRecords &block(std::vector<uint8_t> bytes)
	{
		fields.push_back({width, 0, std::move(bytes)});
		return *this;
	}
	// A record ends: the next one starts where a pointer may.
	void end() { fields.push_back({0, 0, {}}); }

	// Writes them, or says how much room they need: `size` is the buffer's, and `needed` where the size they take goes.
	bool store(uint64_t buffer, uint32_t size, uint64_t needed)
	{
		const auto aligned = [this](size_t at, size_t to) { return (at + to - 1) / to * to; };
		size_t records = 0;
		for (const auto &field : fields)
			records = field.size ? aligned(records, field.size) + field.size : aligned(records, width);
		std::vector<uint8_t> bytes(records, 0);
		size_t at = 0;
		for (const auto &field : fields) {
			if (!field.size) {
				at = aligned(at, width);
				continue;
			}
			at = aligned(at, field.size);
			uint64_t value = field.value;
			if (!field.bytes.empty()) {
				bytes.resize(aligned(bytes.size(), width), 0);
				value = buffer + bytes.size();
				bytes.insert(bytes.end(), field.bytes.begin(), field.bytes.end());
			}
			std::memcpy(bytes.data() + at, &value, field.size);
			at += field.size;
		}
		if (needed)
			call.store<uint32_t>(needed, uint32_t(bytes.size()));
		if (!buffer || size < bytes.size()) {
			call.fail(122);  // ERROR_INSUFFICIENT_BUFFER
			return false;
		}
		call.write(buffer, bytes);
		call.ret(1);
		return true;
	}

private:
	struct Field {
		size_t size;
		uint64_t value;
		std::vector<uint8_t> bytes;
	};
	ApiCall &call;
	const bool wide;
	const size_t width;
	std::vector<Field> fields;
};

inline std::u16string text_of(ApiCall &call, uint64_t address, bool wide)
{
	return !address ? std::u16string() : wide ? call.wide(address) : from_ansi(call.narrow(address), system_ansi_page());
}

}
