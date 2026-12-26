// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#include "wgl_attributes.h"

#include <EGL/eglext.h>
#include <algorithm>

namespace raven {

namespace {

enum ContextAttribute : int32_t {
	context_major = 0x2091, context_minor = 0x2092, context_layer = 0x2093, context_flags = 0x2094, context_release = 0x2097,
	context_reset = 0x8256, context_profile = 0x9126, context_no_error = 0x31b3
};

// Drivers give these errors with the mark of a Windows error in an HRESULT, and programs compare them so.
constexpr uint32_t invalid_version = 0xc0072095, invalid_profile = 0xc0072096, invalid_parameter = 87, invalid_pixel_format = 2000;

enum FormatAttribute : int32_t {
	number_of_formats = 0x2000, draw_to_window, draw_to_bitmap, acceleration, need_palette, need_system_palette, swap_layers, swap_method,
	overlays, underlays, transparent, share_depth = 0x200c, share_stencil, share_accum, support_gdi, support_opengl, double_buffer, stereo,
	pixel_type, color_bits, red_bits, red_shift, green_bits, green_shift, blue_bits, blue_shift, alpha_bits, alpha_shift, accum_bits,
	accum_red, accum_green, accum_blue, accum_alpha, depth_bits, stencil_bits, aux_buffers,
	full_acceleration = 0x2027, swap_undefined = 0x202a, type_rgba = 0x202b, draw_to_pbuffer = 0x202d, transparent_red = 0x2037,
	transparent_index = 0x203b, sample_buffers = 0x2041, samples = 0x2042, srgb_capable = 0x20a9
};

// Attributes a format meets with at least as much as is asked; the others are met by the same value.
bool least(int32_t attribute)
{
	return (attribute >= color_bits && attribute <= aux_buffers && attribute != red_shift && attribute != green_shift && attribute != blue_shift &&
		attribute != alpha_shift) || attribute == sample_buffers || attribute == samples || attribute == overlays || attribute == underlays;
}

}

ContextRequest context_request(std::span<const int32_t> pairs)
{
	int32_t major = 1, minor = 0, flags = 0, profile = 1, reset = 0;
	for (size_t index = 0; index + 1 < pairs.size(); index += 2) {
		const auto value = pairs[index + 1];
		switch (pairs[index]) {
		case context_major: major = value; break;
		case context_minor: minor = value; break;
		case context_layer:
			if (value) return {{}, invalid_pixel_format};
			break;
		case context_flags: flags = value; break;
		case context_profile: profile = value; break;
		case context_reset: reset = value; break;
		case context_release: case context_no_error: break;
		default: return {{}, invalid_parameter};
		}
	}
	constexpr int32_t debug = 1, forward = 2, robust = 4, core = 1, compatible = 2, lose_context = 0x8252, no_notification = 0x8261;
	if (flags & ~(debug | forward | robust)) return {{}, invalid_parameter};
	const int version = major * 10 + minor;
	if (major < 1 || minor < 0 || minor > 9 || (major < 3 && (flags & forward))) return {{}, invalid_version};
	if (version >= 32 && profile != core && profile != compatible) return {{}, invalid_profile};
	ContextRequest request;
	auto &list = request.attributes;
	list = {EGL_CONTEXT_MAJOR_VERSION, major, EGL_CONTEXT_MINOR_VERSION, minor};
	const auto add = [&list](EGLint name, EGLint value) { list.push_back(name); list.push_back(value); };
	if (version >= 32) add(EGL_CONTEXT_OPENGL_PROFILE_MASK, profile == core ? EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT : EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT);
	if (flags & debug) add(EGL_CONTEXT_OPENGL_DEBUG, EGL_TRUE);
	if (flags & forward) add(EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE, EGL_TRUE);
	if (flags & robust) add(EGL_CONTEXT_OPENGL_ROBUST_ACCESS, EGL_TRUE);
	if (reset) {
		if (reset != lose_context && reset != no_notification) return {{}, invalid_parameter};
		add(EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY, reset == lose_context ? EGL_LOSE_CONTEXT_ON_RESET : EGL_NO_RESET_NOTIFICATION);
	}
	list.push_back(EGL_NONE);
	return request;
}

std::optional<int32_t> format_attribute(const WglFormat &format, size_t formats, int32_t attribute)
{
	// The fields of a PIXELFORMATDESCRIPTOR from cColorBits on, which the attributes follow in the same order.
	if (attribute >= color_bits && attribute <= aux_buffers) return format.descriptor[size_t(9 + attribute - color_bits)];
	switch (attribute) {
	case number_of_formats: return int32_t(formats);
	case draw_to_window: case support_opengl: case double_buffer: return 1;
	case acceleration: return full_acceleration;
	case swap_method: return swap_undefined;
	case pixel_type: return type_rgba;
	case sample_buffers: return format.samples ? 1 : 0;
	case samples: return format.samples;
	case srgb_capable: return format.srgb;
	}
	// The planes, palettes, buffers and textures of a surface that Raven's formats don't have.
	if ((attribute > number_of_formats && attribute <= stereo) || (attribute >= draw_to_pbuffer && attribute <= transparent_index) ||
		(attribute >= 0x2070 && attribute <= 0x2087) || (attribute >= 0x20a0 && attribute <= 0x20a8)) return 0;
	return std::nullopt;
}

std::optional<std::vector<int32_t>> choose_formats(std::span<const WglFormat> formats, std::span<const std::pair<int32_t, int32_t>> asked)
{
	std::vector<int32_t> chosen;
	for (size_t index = 0; index < formats.size(); ++index) {
		bool meets = true;
		for (const auto &[attribute, value] : asked) {
			const auto has = format_attribute(formats[index], formats.size(), attribute);
			if (!has) return std::nullopt;
			// How a swap leaves the back buffer is only a wish, and the number of formats asks for nothing.
			if (attribute == swap_method || attribute == number_of_formats) continue;
			meets = meets && (least(attribute) ? *has >= value : *has == value);
		}
		if (meets) chosen.push_back(int32_t(index + 1));
	}
	// Fewer samples come first, and formats without sRGB before the same ones with it.
	std::ranges::stable_sort(chosen, {}, [&formats](int32_t number) {
		const auto &format = formats[size_t(number - 1)];
		return format.samples * 2 + int32_t(format.srgb);
	});
	return chosen;
}

}
