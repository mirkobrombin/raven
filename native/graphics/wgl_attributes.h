// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#pragma once

#include <EGL/egl.h>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// The attribute lists of WGL_ARB_create_context and WGL_ARB_pixel_format.
namespace raven {

// What the host's eglCreateContext is asked for, or the error a program gets for its list.
struct ContextRequest {
	std::vector<EGLint> attributes;
	uint32_t error = 0;
};

ContextRequest context_request(std::span<const int32_t> pairs);

// A pixel format of Raven's: the host's configuration, and the descriptor DescribePixelFormat gives.
struct WglFormat {
	EGLConfig config = nullptr;
	int32_t samples = 0;
	// Whether the surface can take colours as sRGB.
	bool srgb = false;
	std::array<uint8_t, 40> descriptor{};
};

// The value of an attribute, or nothing for a number that names none.
std::optional<int32_t> format_attribute(const WglFormat &format, size_t formats, int32_t attribute);
// The numbers of the formats that have what is asked, the best first; nothing when the list names an unknown attribute.
std::optional<std::vector<int32_t>> choose_formats(std::span<const WglFormat> formats, std::span<const std::pair<int32_t, int32_t>> asked);

}
