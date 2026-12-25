// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#pragma once

#include "kernel_context.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace raven {

// What NtQueryInformationProcess says of the process the runtime runs, beside its basic information: the bytes of a class of information in the
// layout of a program whose pointers have the given width, for a buffer of the given size. Nothing for a class it does not know.
std::optional<std::vector<uint8_t>> process_details(KernelContext &context, uint32_t information, size_t width, uint64_t size);

// The classes that answer with a text, whose description the caller gets in front of it: the image as a device path or a path of a drive, and
// the command line as it stands in the process parameters. Nothing for any other class.
std::optional<std::u16string> process_text(KernelContext &context, uint32_t information, size_t width);

}
