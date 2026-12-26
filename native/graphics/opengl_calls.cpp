// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#define GL_GLEXT_PROTOTYPES
#include "opengl_calls.h"
#include "opengl_pixels.h"

#include <EGL/egl.h>
#include <algorithm>
#include <atomic>
#include <iterator>
#include <memory>

namespace raven {

namespace {

// What a pointer among the arguments names.
struct Passed {
	enum Kind : uint8_t {
		// As many values as another argument says, or as many as times when there is none; so many bytes; or addresses and sizes, which are
		// words of the program.
		values, bytes, words,
		// A string that ends with a zero, and one whose length another argument gives when it isn't negative.
		text, label,
		// What a parameter's name takes or a query writes, which only the driver knows.
		some, query,
		// An image, one pixel, or an image of so many bytes. Images are read from the buffer of pixels, when one is bound, and written there.
		image, pixel, image_bytes,
		// An address the driver keeps and gives back.
		address
	};
	uint8_t index = 0;
	Kind kind = values;
	int8_t count = -1;
	// How many values there are for each one counted; below zero, how many counted ones there are for each value.
	int16_t times = 1;
	// The arguments with the format, the type, the width, the height and the depth.
	std::array<int8_t, 5> sides{-1, -1, -1, -1, -1};
};

constexpr uint8_t no_pointer = 0xff;
constexpr size_t most_bytes = 256U << 20, query_room = 128;

// The host's copy of what one pointer names.
struct Room {
	std::vector<uint8_t> bytes;
	const void *data = nullptr;
	uint64_t address = 0;
	size_t element = 1;
	bool written = false;
};

size_t counted(ApiCall &call, const Passed &passed)
{
	size_t count = 1;
	if (passed.count >= 0) {
		if (call.i32(size_t(passed.count)) < 0 && passed.kind != Passed::words && passed.kind != Passed::bytes) return 0;
		count = size_t(call[size_t(passed.count)]);
		if (count > most_bytes) throw std::runtime_error("OpenGL argument exceeds bounds");
	}
	return passed.times < 0 ? count / size_t(-passed.times) : count * size_t(passed.times);
}

uint32_t side(ApiCall &call, const Passed &passed, size_t which, uint32_t otherwise)
{
	return passed.sides[which] < 0 ? otherwise : call.u32(size_t(passed.sides[which]));
}

// What a parameter's name takes is known to the driver alone: as much as can be read of the most any name takes.
std::vector<uint8_t> lenient_input(ApiCall &call, uint64_t address, size_t element)
{
	for (size_t count = 16; count > 1; count /= 2) {
		try {
			auto bytes = call.read(address, count * element);
			bytes.resize(16 * element);
			return bytes;
		} catch (const ApiFault &) {
		}
	}
	auto bytes = call.read(address, element);
	bytes.resize(16 * element);
	return bytes;
}

template<typename Element> void prepare(ApiCall &call, const Passed &passed, Room &room)
{
	using Value = std::remove_cv_t<Element>;
	constexpr bool constant = std::is_const_v<Element>;
	if constexpr (!std::is_void_v<Value>) room.element = sizeof(Value);
	const uint64_t address = room.address = call[passed.index];
	const auto fill = [&](size_t size) {
		if (size > most_bytes) throw std::runtime_error("OpenGL argument exceeds bounds");
		if (!address) return;
		room.bytes = call.read(address, size);
		if (!constant) {
			call.write(address, room.bytes);
			room.written = true;
		}
		// A list of nothing still has an address, which some drivers ask for.
		if (room.bytes.empty()) room.bytes.resize(1), room.written = false;
		room.data = room.bytes.data();
	};
	switch (passed.kind) {
	case Passed::address: room.data = reinterpret_cast<const void *>(address); return;
	case Passed::values: fill(counted(call, passed) * room.element); return;
	case Passed::bytes: fill(counted(call, passed)); return;
	case Passed::words: {
		const size_t count = counted(call, passed), width = call.pointer_width();
		if (!address) return;
		const auto words = call.read(address, count * width);
		room.bytes.resize(std::max<size_t>(count, 1) * sizeof(int64_t));
		for (size_t index = 0; index < count; ++index) {
			int64_t value = 0;
			if (width == 4) {
				int32_t narrow;
				std::memcpy(&narrow, words.data() + index * width, sizeof(narrow));
				value = narrow;
			} else std::memcpy(&value, words.data() + index * width, sizeof(value));
			std::memcpy(room.bytes.data() + index * sizeof(value), &value, sizeof(value));
		}
		room.data = room.bytes.data();
		return;
	}
	case Passed::label:
		if (call.i32(size_t(passed.count)) >= 0) { fill(counted(call, passed)); return; }
		[[fallthrough]];
	case Passed::text: {
		if (!address) return;
		const auto text = call.narrow(address, 16 * 1024 * 1024);
		room.bytes.assign(text.begin(), text.end());
		room.bytes.push_back(0);
		room.data = room.bytes.data();
		return;
	}
	case Passed::some:
		if (address) room.bytes = lenient_input(call, address, room.element), room.data = room.bytes.data();
		return;
	case Passed::query:
		if (address) room.bytes.resize(query_room * room.element), room.data = room.bytes.data();
		return;
	case Passed::pixel:
		if (address) fill(pixel_bytes(side(call, passed, 0, 0), side(call, passed, 1, 0)));
		return;
	case Passed::image:
	case Passed::image_bytes: {
		if (bound_buffer(constant ? GL_PIXEL_UNPACK_BUFFER_BINDING : GL_PIXEL_PACK_BUFFER_BINDING)) {
			room.data = reinterpret_cast<const void *>(address);
			return;
		}
		fill(passed.kind == Passed::image_bytes ? counted(call, passed) : pixel_size(GLsizei(side(call, passed, 2, 1)),
			GLsizei(side(call, passed, 3, 1)), GLsizei(side(call, passed, 4, 1)), side(call, passed, 0, 0), side(call, passed, 1, 0), !constant));
		return;
	}
	}
}

template<typename T> T argument(ApiCall &call, const std::array<uint64_t, 4> &floating, std::vector<Room> &rooms, size_t index)
{
	if constexpr (std::is_pointer_v<T>) return static_cast<T>(const_cast<void *>(rooms[index].data));
	else return scalar_argument<T>(call, floating, index);
}

template<typename Result, typename... Args, size_t... Index>
void make_call(ApiCall &call, void (*host)(), std::span<const Passed> passed, std::type_identity<Result(Args...)>, std::index_sequence<Index...>)
{
	const auto function = reinterpret_cast<Result (*)(Args...)>(host);
	std::array<uint64_t, 4> floating{};
	if constexpr ((std::is_floating_point_v<Args> || ...)) floating = float_arguments(call);
	std::vector<Room> rooms(sizeof...(Args));
	Room *queried = nullptr;
	for (const auto &one : passed) {
		([&] {
			if constexpr (std::is_pointer_v<Args>)
				if (one.index == Index) prepare<std::remove_pointer_t<Args>>(call, one, rooms[Index]);
		}(), ...);
		if (one.kind == Passed::query && rooms[one.index].data) queried = &rooms[one.index];
	}
	const auto run = [&]() -> uint64_t {
		if constexpr (std::is_void_v<Result>) {
			function(argument<Args>(call, floating, rooms, Index)...);
			return 0;
		} else return uint64_t(function(argument<Args>(call, floating, rooms, Index)...));
	};
	// A query writes the same values each time it is asked, so asking twice over different fills shows how many it writes.
	std::vector<uint8_t> first;
	if (queried) {
		std::ranges::fill(queried->bytes, uint8_t(0x5a));
		run();
		first = queried->bytes;
		std::ranges::fill(queried->bytes, uint8_t(0xa5));
	}
	const auto result = run();
	if (queried) {
		size_t size = 0;
		for (size_t index = 0; index < first.size(); ++index)
			if (first[index] != 0x5a || queried->bytes[index] != 0xa5) size = index + 1;
		size = (size + queried->element - 1) / queried->element * queried->element;
		if (size) call.write(queried->address, std::span(queried->bytes).first(size));
	}
	for (const auto &room : rooms)
		if (room.written) call.write(room.address, room.bytes);
	if constexpr (!std::is_void_v<Result>) call.ret(result);
}

template<typename Function> struct Shape;
template<typename Result, typename... Args> struct Shape<Result(Args...)> {
	static constexpr uint32_t count = sizeof...(Args);
	static void make(ApiCall &call, void (*host)(), std::span<const Passed> passed)
	{
		make_call(call, host, passed, std::type_identity<Result(Args...)>{}, std::index_sequence_for<Args...>{});
	}
};

struct Row {
	const char *name;
	uint32_t count, wide;
	void (*make)(ApiCall &, void (*)(), std::span<const Passed>);
	std::array<Passed, 6> passed;
	uint8_t pointers;
};

#define RAVEN_GL_ALIAS(...)
#define RAVEN_GL_WRITTEN(...)
#define RAVEN_GL_WITHHELD(...)
#define RAVEN_GL_ROW(name, by, wide, function, ...) row_of<function>(#name, wide __VA_OPT__(, ) __VA_ARGS__),

// The pointers of a row come as lists in braces, which name no type of their own.
template<typename Function> constexpr Row row_of(const char *name, uint32_t wide, Passed a = {no_pointer}, Passed b = {no_pointer},
	Passed c = {no_pointer}, Passed d = {no_pointer}, Passed e = {no_pointer}, Passed f = {no_pointer})
{
	const std::array all{a, b, c, d, e, f};
	uint8_t pointers = 0;
	while (pointers < all.size() && all[pointers].index != no_pointer) ++pointers;
	return {name, Shape<Function>::count, wide, Shape<Function>::make, all, pointers};
}

constexpr Row rows[] = {
#include "opengl_calls.inc"
};

#undef RAVEN_GL_ALIAS
#undef RAVEN_GL_WRITTEN
#undef RAVEN_GL_WITHHELD
#undef RAVEN_GL_ROW

}

std::span<const OpenGLCall> opengl_calls()
{
#define RAVEN_GL_ALIAS(name, target, by) {#name, #target, by, {}},
#define RAVEN_GL_WRITTEN(name, by) {#name, {}, by, TypedSignature<decltype(name)>::of(#name)},
#define RAVEN_GL_WITHHELD(...)
#define RAVEN_GL_ROW(name, by, wide, function, ...) {#name, {}, by, {#name, Shape<function>::count, wide}},
	static const auto sorted = [] {
		std::vector<OpenGLCall> calls{
#include "opengl_calls.inc"
		};
		std::ranges::sort(calls, {}, &OpenGLCall::name);
		return calls;
	}();
#undef RAVEN_GL_ALIAS
#undef RAVEN_GL_WRITTEN
#undef RAVEN_GL_WITHHELD
#undef RAVEN_GL_ROW
	return sorted;
}

const OpenGLCall *find_opengl_call(std::string_view name)
{
	const auto calls = opengl_calls();
	const auto found = std::ranges::lower_bound(calls, name, {}, &OpenGLCall::name);
	return found != calls.end() && found->name == name ? &*found : nullptr;
}

bool offers_call(const OpenGLCall &call, int version, const std::set<std::string, std::less<>> &extensions)
{
	for (auto rest = call.providers; !rest.empty();) {
		const auto end = std::min(rest.find(' '), rest.size());
		const auto one = rest.substr(0, end);
		rest.remove_prefix(std::min(end + 1, rest.size()));
		if (one.size() == 3 && one[1] == '.') {
			if (version >= (one[0] - '0') * 10 + (one[2] - '0')) return true;
		} else if (extensions.contains("GL_" + std::string(one))) return true;
	}
	return false;
}

bool offers_extension(std::string_view name)
{
#define RAVEN_GL_ALIAS(...)
#define RAVEN_GL_WRITTEN(...)
#define RAVEN_GL_WITHHELD(name) #name,
#define RAVEN_GL_ROW(...)
	static constexpr std::string_view withheld[] = {
#include "opengl_calls.inc"
	};
#undef RAVEN_GL_ALIAS
#undef RAVEN_GL_WRITTEN
#undef RAVEN_GL_WITHHELD
#undef RAVEN_GL_ROW
	return std::ranges::find(withheld, name) == std::end(withheld);
}

void register_opengl_rows(const CallPlacer &place)
{
	for (const auto &row : rows)
		place(Signature{row.name, row.count, row.wide}, true, [&row, host = std::make_shared<std::atomic<void (*)()>>(nullptr)](ApiCall &call) {
			auto function = host->load(std::memory_order_relaxed);
			if (!function) {
				function = reinterpret_cast<void (*)()>(eglGetProcAddress(row.name));
				if (!function) { call.fail(127); return; }
				host->store(function, std::memory_order_relaxed);
			}
			row.make(call, function, std::span(row.passed).first(row.pointers));
		});
}

}
