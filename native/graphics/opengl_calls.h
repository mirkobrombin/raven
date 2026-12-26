// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#pragma once

#include "opengl_arguments.h"

#include <set>
#include <string>

// The calls of OpenGL 4 and of the extensions, which opengl_calls.inc lists as the registry of OpenGL describes them.
namespace raven {

struct OpenGLCall {
	std::string_view name;
	// The call that answers for this one, empty for a call of its own.
	std::string_view alias;
	// The version and the extensions the call belongs to, separated by spaces.
	std::string_view providers;
	Signature passed;
};

// All of them, sorted by name.
std::span<const OpenGLCall> opengl_calls();
const OpenGLCall *find_opengl_call(std::string_view name);
// Whether a context of the version, ten times the major number and the minor one, with the extensions has a call.
bool offers_call(const OpenGLCall &call, int version, const std::set<std::string, std::less<>> &extensions);
// Whether a program is told of an extension: Raven has all its calls.
bool offers_extension(std::string_view name);

// Registers the calls whose arguments the registry describes, each made through the host's driver.
void register_opengl_rows(const CallPlacer &place);

}
