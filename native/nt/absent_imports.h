#pragma once

#include "memory.h"
#include "../pe/module_set.h"

#include <span>
#include <string>

namespace raven {

// Gives each import that was left unbound because the runtime's library lacks the function a small one that raises the exception Wine
// raises for it, naming the library and the function: a program that never calls it runs, and one that does can handle it. To be called
// once the images that were bound last are mapped.
void place_absent_imports(ModuleSet &modules, NativeProcess &process, NativeMemory &memory);
// The library and the function an exception record names when it is the one above, as LIBRARY!FUNCTION; empty for any other exception.
std::string absent_function(NativeProcess &process, std::span<const uint8_t> record, size_t width);

}
