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

void NativeDesktop::register_font_files(ApiRegistry &registry)
{
	const auto face_of = [this](uint64_t handle) {
		const auto *const dc = objects.dc(handle);
		const auto *const font = dc ? context_font(objects, *dc) : nullptr;
		if (!font)
			throw error_invalid_handle;
		return objects.text().logical_face(font->definition);
	};
	// Every font has one file.
	const auto source_of = [this](ApiCall &call) {
		return call.u32(1) ? std::nullopt : objects.text().face_source(call.u32(0));
	};
	registry.add("GdiRealizationInfo", 2, [=](ApiCall &call) {
		try {
			const uint32_t face = face_of(call[0]).face;
			const uint32_t values[] = {face ? scalable : 1, face + 1, face};
			call.write(call[1], std::span(reinterpret_cast<const uint8_t *>(values), sizeof values));
			call.ret(1);
		} catch (const uint32_t &error) {
			call.fail(error, 0);
		}
	});
	registry.add("GetFontRealizationInfo", 2, [=, this](ApiCall &call) {
		const auto size = call.load<uint32_t>(call[1]);
		if (size != 16 && size != 24) {
			call.fail(error_invalid_parameter, 0);
			return;
		}
		try {
			const auto use = face_of(call[0]);
			const auto source = objects.text().face_source(use.face);
			// The number of files, then the place of the face in its file and the styles that are simulated, half a word each.
			const uint32_t simulated = (use.embolden ? simulated_bold : 0) | (use.slant ? simulated_oblique : 0);
			const uint32_t values[] = {size, use.face ? scalable : 1, use.face + 1, use.face, 1, uint32_t(source ? source->index & 0xffff : 0) | simulated << 16};
			call.write(call[1], std::span(reinterpret_cast<const uint8_t *>(values), size));
			call.ret(1);
		} catch (const uint32_t &error) {
			call.fail(error, 0);
		}
	});
	registry.add("GetFontFileInfo", 5, [=, this](ApiCall &call) {
		const FontBytes file(source_of(call));
		if (!file) {
			call.fail(error_invalid_parameter, 0);
			return;
		}
		const auto path = dos_path && !file.path.empty() ? dos_path(file.path) : std::u16string();
		// As much as the structure with a path of one character, whose end is padded, and the whole path once more.
		const size_t needed = path_offset + 8 + (path.size() + 1) * 2;
		if (call[4])
			call.store_pointer(call[4], needed);
		if (!call[2] || call[3] < needed) {
			call.fail(error_insufficient_buffer, 0);
			return;
		}
		call.store<uint64_t>(call[2], file.written);
		call.store<uint64_t>(call[2] + 8, file.size);
		call.put_wide(call[2] + path_offset, path, path.size() + 1);
		call.ret(1);
	});
	registry.add("GetFontFileData", process.mode() == NativeMode::x86 ? 6 : 5, [=](ApiCall &call) {
		const bool narrow = call.pointer_width() == 4;
		const uint64_t offset = narrow ? call.u32(2) | uint64_t(call.u32(3)) << 32 : call[2];
		const uint64_t buffer = call[narrow ? 4 : 3], size = call[narrow ? 5 : 4];
		const FontBytes file(source_of(call));
		if (!file || offset > file.size || size > file.size - offset) {
			call.fail(error_invalid_parameter, 0);
			return;
		}
		if (!size) {
			call.ret(1);
			return;
		}
		if (!buffer) {
			call.fail(error_no_access, 0);
			return;
		}
		std::vector<uint8_t> bytes(size);
		if (!file.read(offset, bytes)) {
			call.fail(error_not_enough_memory, 0);
			return;
		}
		call.write(buffer, bytes);
		call.ret(1);
	});
}

#else

void NativeDesktop::register_font_files(ApiRegistry &) {}

#endif

}
