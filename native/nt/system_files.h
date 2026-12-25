// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

namespace raven {

// The version resource a system library of this name carries.
std::vector<uint8_t> system_version(std::u16string_view name);
// The program image that stands in the system directory for a library the runtime answers for: its exports, each a function that does nothing,
// and its version. The loader never takes it; it is there for programs that look for the file, open it or read its exports.
std::vector<uint8_t> system_file(std::string_view library, bool is_64);
// Writes those files into the system directories of a prefix, where none stands yet; once for each prefix.
void place_system_files(const std::filesystem::path &root);

}
