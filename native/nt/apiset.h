#pragma once

#include <string>
#include <string_view>

namespace raven {

// Windows API set contracts ("api-ms-win-core-synch-l1-2-0") are virtual names for functions that live in
// system libraries. Returns the library that Raven serves the contract from, or empty when the name is no contract.
std::string apiset_host(std::string_view name);
// The C runtimes of the first compilers for Windows are the later one under older names. Returns the library that Raven serves them from
// when neither the program nor the prefix has its own copy, or empty when the name is none of theirs.
std::string_view older_runtime_host(std::string_view name);
bool apiset_implemented(std::string_view name);

}
