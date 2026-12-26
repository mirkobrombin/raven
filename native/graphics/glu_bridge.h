// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#pragma once

#include "opengl_arguments.h"

#include <memory>

namespace raven {

// The objects of the OpenGL utility library: quadrics, tessellators and curved surfaces. The host's library does the work; the guest
// holds a token for each object, and the functions it registers are run as the library calls them.
class GluBridge {
public:
	explicit GluBridge(NativeProcess &process);
	~GluBridge();
	void set_call(GuestInvoke invoke);
	void register_api(const CallPlacer &place);

private:
	struct State;
	std::unique_ptr<State> state;
};

}
