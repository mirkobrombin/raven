#pragma once

#include "mapping.h"
#include "nt/api.h"

#include <cstring>
#include <functional>
#include <optional>
#include <vector>

namespace raven {

inline DesktopRect read_rectangle(const ApiCall &call, uint64_t address)
{
	std::array<int32_t, 4> edges;
	std::memcpy(edges.data(), call.read(address, 16).data(), 16);
	return {edges[0], edges[1], edges[2], edges[3]};
}

template <typename Value> uint64_t lend_values(ApiCall &call, const std::vector<Value> &values)
{
	std::vector<uint8_t> bytes(values.size() * sizeof(Value));
	std::memcpy(bytes.data(), values.data(), bytes.size());
	return call.lend(std::move(bytes));
}

inline uint64_t lend_rectangle(ApiCall &call, const DesktopRect &rect)
{
	return lend_values(call, std::vector<int32_t>{rect.left, rect.top, rect.right, rect.bottom});
}

// A coordinate as the argument word a handler takes.
inline uint64_t word(int32_t value)
{
	return uint64_t(uint32_t(value));
}

// What a drawing handler is given on a mapped context.
struct MappedDrawing {
	ApiCall &call;
	DesktopDC &dc;
	const DeviceMap &map;
	const ApiHandler &handler;
	// Where the call leaves the current position in logical units, when it is known better than by converting it back.
	std::optional<std::array<int32_t, 2>> position{};

	// Answers the call through a handler that takes pixels.
	void answer(const ApiHandler &through, std::vector<uint64_t> words)
	{
		auto converted = call.with(std::move(words));
		through(converted);
		call.ret(converted.result);
	}
	std::vector<uint64_t> words() const
	{
		std::vector<uint64_t> copy;
		for (size_t i = 0; i < call.count(); ++i)
			copy.push_back(call[i]);
		return copy;
	}
};

using MappedBody = std::function<void(MappedDrawing &)>;

// Puts the conversion in front of a registered drawing handler, whose context is its first argument, for the contexts that are mapped.
void wrap_mapped(ApiRegistry &registry, DesktopObjects &objects, std::string_view name, MappedBody body);

}
