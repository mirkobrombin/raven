// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#pragma once

#include "opengl_arguments.h"

namespace raven {

class DesktopObjects;

// wglUseFontBitmaps and wglUseFontOutlines: the glyphs of a device context's font as display lists of the current context. The finder
// answers for the drawing calls of the desktop.
void register_wgl_fonts(const CallPlacer &place, DesktopObjects &objects, CallFinder find);

}
