// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "api.h"
#include "gdi.h"
#include "mapping.h"
#include "nt/kernel_context.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

// The file behind the font of a context, which DirectWrite and programs that draw text themselves ask GDI for: a number stands for the
// face, and the calls after that take it.

namespace raven {

#ifdef RAVEN_SKIA

namespace {

constexpr uint32_t error_invalid_handle = 6, error_not_enough_memory = 8, error_invalid_parameter = 87, error_insufficient_buffer = 122, error_no_access = 998;
constexpr uint32_t scalable = 3;
constexpr size_t path_offset = 16;

// What the simulated styles are told as.
constexpr uint32_t simulated_bold = 1, simulated_oblique = 2;

// The bytes of a font, wherever they are: a file of the host, or memory a program handed over, which has neither a name nor a time.
struct FontBytes {
	int descriptor = -1;
	uint64_t size = 0, written = 0;
	std::string path;
	std::shared_ptr<const std::vector<uint8_t>> memory;

	explicit FontBytes(const std::optional<FontSource> &source)
	{
		if (!source)
			return;
		memory = source->bytes;
		if (memory) {
			size = memory->size();
			return;
		}
		path = source->path;
		struct stat about {};
		descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
		if (descriptor < 0 || ::fstat(descriptor, &about) < 0)
			return;
		size = uint64_t(about.st_size);
		written = uint64_t(about.st_mtim.tv_sec) * 10000000 + uint64_t(about.st_mtim.tv_nsec) / 100 + filetime_epoch_offset;
	}
	~FontBytes()
	{
		if (descriptor >= 0)
			::close(descriptor);
	}
	FontBytes(const FontBytes &) = delete;
	FontBytes &operator=(const FontBytes &) = delete;

	explicit operator bool() const { return memory || descriptor >= 0; }
	bool read(uint64_t offset, std::span<uint8_t> out) const
	{
		if (memory) {
			std::copy_n(memory->begin() + ptrdiff_t(offset), out.size(), out.begin());
			return true;
		}
		return ::pread(descriptor, out.data(), out.size(), off_t(offset)) == ssize_t(out.size());
	}
};

}
