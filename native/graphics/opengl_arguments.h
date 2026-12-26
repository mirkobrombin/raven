// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#pragma once

#include "nt/api.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// How the calls of OpenGL and of its utility library reach the host's: their arguments, and the guest memory they name.
namespace raven {

// How a 32-bit program passes a call's arguments: each takes one word of the stack, and those marked in wide take two.
struct Signature {
	std::string_view name;
	uint32_t count = 0, wide = 0;
	constexpr uint32_t words() const { return count + uint32_t(std::popcount(wide)); }
};

template<typename Result, typename... Args> constexpr Signature signature(std::string_view name, Result (*)(Args...))
{
	Signature result{name, sizeof...(Args), 0};
	uint32_t index = 0;
	((result.wide |= uint32_t(std::is_same_v<Args, double>) << index++), ...);
	// The time a wait may take is the one whole number of 64 bits; the host's type for it is also that of sizes, which are words.
	if (name == "glClientWaitSync" || name == "glWaitSync") result.wide = 1U << 2;
	return result;
}

template<typename Function> struct TypedSignature;
template<typename Result, typename... Args> struct TypedSignature<Result(Args...)> {
	static constexpr Signature of(std::string_view name) { return signature(name, static_cast<Result (*)(Args...)>(nullptr)); }
};

// The first four arguments as a call passes numbers with a fraction: in registers of their own, or among the words of a 32-bit program.
inline std::array<uint64_t, 4> float_arguments(ApiCall &call)
{
	if (call.pointer_width() == 8) return call.process.api_float_arguments();
	std::array<uint64_t, 4> result{};
	for (size_t index = 0; index < std::min(result.size(), call.count()); ++index) result[index] = call[index];
	return result;
}

template<typename T> T scalar_argument(ApiCall &call, const std::array<uint64_t, 4> &floating, size_t index)
{
	static_assert(!std::is_pointer_v<T>);
	if constexpr (std::is_floating_point_v<T>) {
		const auto bits = index < floating.size() ? floating[index] : call[index];
		T value;
		std::memcpy(&value, &bits, sizeof(value));
		return value;
	} else return T(call[index]);
}

// Has a function fill count values of the guest's, which must be readable and writable before it runs.
template<typename T, typename Function> void output(ApiCall &call, uint64_t address, size_t count, Function function)
{
	if (count > (256ULL << 20) / sizeof(T)) throw std::runtime_error("OpenGL output exceeds bounds");
	if (!count) { function(static_cast<T *>(nullptr)); return; }
	auto bytes = call.read(address, count * sizeof(T));
	call.write(address, bytes);
	std::vector<T> values(count);
	std::memcpy(values.data(), bytes.data(), bytes.size());
	function(values.data());
	call.write(address, {reinterpret_cast<const uint8_t *>(values.data()), bytes.size()});
}

template<typename T> std::vector<T> input(ApiCall &call, uint64_t address, size_t count)
{
	if (count > (256ULL << 20) / sizeof(T)) throw std::runtime_error("OpenGL input exceeds bounds");
	std::vector<T> values(count);
	if (count) {
		const auto bytes = call.read(address, count * sizeof(T));
		std::memcpy(values.data(), bytes.data(), bytes.size());
	}
	return values;
}

// Adds a call to the registry. One that draws needs the calling thread's context, which is made the host's current one first.
using CallPlacer = std::function<void(const Signature &, bool draws, ApiHandler)>;
using CallFinder = std::function<std::optional<std::pair<uint32_t, ApiHandler>>(std::string_view name)>;
using GuestInvoke = std::function<NativeResult(uint64_t address, std::span<const uint64_t> arguments)>;

}
