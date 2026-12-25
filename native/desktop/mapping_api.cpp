#include "api.h"
#include "gdi.h"
#include "mapping.h"
#include "nt/api.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace raven {

namespace {

constexpr std::array<float, 6> identity{1, 0, 0, 1, 0, 0};

Transform read_transform(const ApiCall &call, uint64_t address)
{
	std::array<float, 6> value{};
	std::memcpy(value.data(), call.read(address, 24).data(), 24);
	return {value[0], value[1], value[2], value[3], value[4], value[5]};
}

std::array<float, 6> narrowed(const Transform &transform)
{
	std::array<float, 6> value;
	for (size_t i = 0; i < value.size(); ++i)
		value[i] = float(transform[i]);
	return value;
}

void write_transform(const ApiCall &call, uint64_t address, const std::array<float, 6> &value)
{
	call.write(address, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(value.data()), 24));
}

DeviceSize size_of(const DesktopObjects &objects, const DesktopDC &dc)
{
	if (dc.resolution)
		return {(*dc.resolution)[0], (*dc.resolution)[1], (*dc.resolution)[2], (*dc.resolution)[3]};
	const auto caps = [&](int32_t index) { return std::max<int32_t>(1, int32_t(device_caps(objects, dc, index))); };
	return {caps(8), caps(10), caps(4), caps(6)};
}

}

void NativeDesktop::register_mapping_api(ApiRegistry &registry)
{
	const auto add = [this, &registry](std::string_view name, uint32_t words, std::function<void(ApiCall &, DesktopDC &)> body) {
		registry.add(name, words, [this, body = std::move(body)](ApiCall &call) {
			auto *dc = objects.dc(call[0]);
			if (!dc)
				throw uint32_t(6);
			body(call, *dc);
		});
	};
	const auto put_pair = [](const ApiCall &call, uint64_t address, int32_t x, int32_t y) {
		if (address) {
			call.store<int32_t>(address, x);
			call.store<int32_t>(address + 4, y);
		}
	};
	add("GetMapMode", 1, [](ApiCall &call, DesktopDC &dc) { call.ret(dc.mapping.mode); });
	add("SetMapMode", 2, [this](ApiCall &call, DesktopDC &dc) {
		const auto previous = dc.mapping.mode;
		if (call.u32(1) == previous) {
			call.ret(previous);
			return;
		}
		if (!set_map_mode(dc, call.u32(1), size_of(objects, dc)))
			throw uint32_t(87);
		call.ret(previous);
	});
	// SetVirtualResolution(dc, pixels, lines, millimetres, millimetres): all zero gives the device's back.
	add("SetVirtualResolution", 5, [](ApiCall &call, DesktopDC &dc) {
		const std::array<int32_t, 4> size{call.i32(1), call.i32(2), call.i32(3), call.i32(4)};
		const auto zeros = std::count(size.begin(), size.end(), 0);
		if (zeros && zeros != 4)
			throw uint32_t(87);
		dc.resolution = zeros ? std::nullopt : std::optional(size);
		call.ret(1);
	});
	// The extents belong to the program in MM_ISOTROPIC and MM_ANISOTROPIC alone; the other modes keep theirs, and the calls succeed.
	struct Extents {
		int32_t DesktopMapping::*x, DesktopMapping::*y;
	};
	const Extents window{&DesktopMapping::window_width, &DesktopMapping::window_height};
	const Extents viewport{&DesktopMapping::viewport_width, &DesktopMapping::viewport_height};
	const auto set_extents = [this](DesktopDC &dc, const Extents &which, int32_t x, int32_t y) {
		if (dc.mapping.mode < 7)
			return true;
		if (!x || !y)
			return false;
		dc.mapping.*which.x = x;
		dc.mapping.*which.y = y;
		if (dc.mapping.mode == 7)
			keep_isotropic(dc, size_of(objects, dc));
		settle_mapping(dc);
		return true;
	};
	for (const auto &[name, which] : {std::pair{"SetWindowExtEx", window}, std::pair{"SetViewportExtEx", viewport}})
		add(name, 4, [=](ApiCall &call, DesktopDC &dc) {
			put_pair(call, call[3], dc.mapping.*which.x, dc.mapping.*which.y);
			call.ret(set_extents(dc, which, call.i32(1), call.i32(2)));
		});
	for (const auto &[name, which] : {std::pair{"GetWindowExtEx", window}, std::pair{"GetViewportExtEx", viewport}})
		add(name, 2, [=](ApiCall &call, DesktopDC &dc) {
			put_pair(call, call[1], dc.mapping.*which.x, dc.mapping.*which.y);
			call.ret(1);
		});
	// Scale...ExtEx(dc, x numerator, x denominator, y numerator, y denominator, previous): an extent never scales away to nothing.
	for (const auto &[name, which] : {std::pair{"ScaleWindowExtEx", window}, std::pair{"ScaleViewportExtEx", viewport}})
		add(name, 6, [=](ApiCall &call, DesktopDC &dc) {
			const int32_t x = dc.mapping.*which.x, y = dc.mapping.*which.y;
			put_pair(call, call[5], x, y);
			if (dc.mapping.mode < 7) {
				call.ret(1);
				return;
			}
			if (!call.i32(1) || !call.i32(2) || !call.i32(3) || !call.i32(4))
				throw uint32_t(87);
			const auto scaled = [](int32_t extent, int32_t numerator, int32_t denominator) {
				const auto value = int32_t(int64_t(extent) * numerator / denominator);
				return value ? value : 1;
			};
			call.ret(set_extents(dc, which, scaled(x, call.i32(1), call.i32(2)), scaled(y, call.i32(3), call.i32(4))));
		});
	// The origins, set or moved: the window's is a logical point, the viewport's the device point it lies on.
	struct Origin {
		int32_t DesktopDC::*x, DesktopDC::*y;
	};
	const Origin window_origin{&DesktopDC::window_org_x, &DesktopDC::window_org_y};
	const Origin viewport_origin{&DesktopDC::viewport_org_x, &DesktopDC::viewport_org_y};
	struct Mover {
		const char *name;
		Origin origin;
		bool offset;
	};
	for (const auto &mover : {Mover{"SetWindowOrgEx", window_origin, false}, Mover{"SetViewportOrgEx", viewport_origin, false},
			Mover{"OffsetWindowOrgEx", window_origin, true}, Mover{"OffsetViewportOrgEx", viewport_origin, true}})
		add(mover.name, 4, [=](ApiCall &call, DesktopDC &dc) {
			auto &x = dc.*mover.origin.x, &y = dc.*mover.origin.y;
			put_pair(call, call[3], x, y);
			x = call.i32(1) + (mover.offset ? x : 0);
			y = call.i32(2) + (mover.offset ? y : 0);
			settle_mapping(dc);
			call.ret(1);
		});
	for (const auto &[name, origin] : {std::pair{"GetWindowOrgEx", window_origin}, std::pair{"GetViewportOrgEx", viewport_origin}})
		add(name, 2, [=](ApiCall &call, DesktopDC &dc) {
			put_pair(call, call[1], dc.*origin.x, dc.*origin.y);
			call.ret(1);
		});
	add("SetWorldTransform", 2, [](ApiCall &call, DesktopDC &dc) {
		if (dc.graphics_mode != 2 || !call[1])
			throw uint32_t(87);
		const auto world = read_transform(call, call[1]);
		if (!inverse(world))
			throw uint32_t(87);
		dc.world = narrowed(world);
		settle_mapping(dc);
		call.ret(1);
	});
	add("GetWorldTransform", 2, [](ApiCall &call, DesktopDC &dc) {
		if (!call[1])
			throw uint32_t(87);
		write_transform(call, call[1], dc.world);
		call.ret(1);
	});
	// ModifyWorldTransform(dc, matrix, mode): the identity (1), which takes no matrix and which any context may ask for, the matrix
	// applied before the transform there is (2) or after it (3).
	add("ModifyWorldTransform", 3, [](ApiCall &call, DesktopDC &dc) {
		const uint32_t mode = call.u32(2);
		if (mode < 1 || mode > 3 || (mode != 1 && (dc.graphics_mode != 2 || !call[1])))
			throw uint32_t(87);
		if (mode == 1) {
			dc.world = identity;
		} else {
			const Transform world{dc.world[0], dc.world[1], dc.world[2], dc.world[3], dc.world[4], dc.world[5]};
			const auto given = read_transform(call, call[1]);
			dc.world = narrowed(mode == 2 ? multiply(given, world) : multiply(world, given));
		}
		settle_mapping(dc);
		call.ret(1);
	});
	// GetTransform(dc, which, matrix): world to page (0x203), page to device (0x304), world to device (0x204) and device to world (0x402).
	// GDI+ reads world to device to place what it draws on a context whose coordinates a program changed.
	add("GetTransform", 3, [](ApiCall &call, DesktopDC &dc) {
		const uint32_t which = call.u32(1);
		if (!call[2] || (which != 0x203 && which != 0x304 && which != 0x204 && which != 0x402))
			throw uint32_t(87);
		const auto back = which == 0x402 ? inverse(device_transform(dc)) : std::nullopt;
		if (which == 0x402 && !back)
			throw uint32_t(87);
		write_transform(call, call[2], which == 0x203 ? dc.world : narrowed(which == 0x304 ? page_transform(dc) : back ? *back : device_transform(dc)));
		call.ret(1);
	});
	for (const bool to_device : {true, false})
		registry.add(to_device ? "LPtoDP" : "DPtoLP", 3, [this, to_device](ApiCall &call) {
			// An unknown device context fails silently, and a non-positive count has nothing to convert.
			const auto *dc = objects.dc(call[0]);
			const int32_t count = call.i32(2);
			if (!dc)
				return call.ret(0);
			if (count > 65536)
				return call.fail(120, 0);
			const auto transform = to_device ? device_transform(*dc) : inverse(device_transform(*dc));
			if (!transform)
				return call.ret(0);
			for (int32_t i = 0; i < count; ++i) {
				const auto at = call[1] + uint64_t(i) * 8;
				const auto point = apply(*transform, call.load<int32_t>(at), call.load<int32_t>(at + 4));
				call.store<int32_t>(at, int32_t(std::floor(point[0] + 0.5)));
				call.store<int32_t>(at + 4, int32_t(std::floor(point[1] + 0.5)));
			}
			call.ret(1);
		});
}

}
