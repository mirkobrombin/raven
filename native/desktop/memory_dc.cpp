#include "api.h"
#include "drawn_memory.h"

#include <algorithm>
#include <map>

// Contexts that draw in memory of the program (D3DKMTCreateDCFromMemory), which is how Direct3D gives a context for a surface. GDI here
// draws in pixels of its own, so they are a copy: the memory is read when the context is made, and written when the program flushes what it
// drew or gives the context back, which it does before the surface is used again.

namespace raven {

namespace {

constexpr uint32_t success = 0, invalid_parameter = 0xc000000d, no_memory = 0xc0000017;

struct PixelFormat {
	uint32_t format, bits;
	std::array<uint32_t, 3> masks{};
};

// The D3DDDIFORMATs GDI can draw in.
constexpr PixelFormat formats[] = {{20, 24}, {21, 32}, {22, 32}, {23, 16, {0xf800, 0x7e0, 0x1f}}, {24, 16, {0x7c00, 0x3e0, 0x1f}}, {25, 16, {0x7c00, 0x3e0, 0x1f}},
	{41, 8}};

// Where a structure of the call has its fields.
struct Fields {
	explicit Fields(size_t width) : width(width) {}
	size_t width;
	uint64_t context() const { return width == 8 ? 24 : 20; }
	uint64_t colours() const { return context() + width; }
	uint64_t made_context() const { return colours() + width; }
	uint64_t made_bitmap() const { return made_context() + width; }
};

}

void DrawnMemory::take(NativeProcess &process, DesktopBitmap &bitmap) const
{
	const auto pixels = bitmap.pixels();
	for (uint32_t row = 0; row < bitmap.height; ++row) {
		const auto bytes = process.read_memory(address + uint64_t(row) * pitch, row_bytes);
		std::copy(bytes.begin(), bytes.end(), pixels.begin() + ptrdiff_t(size_t(row) * bitmap.stride));
	}
}

void DrawnMemory::give(NativeProcess &process, const DesktopBitmap &bitmap) const
{
	const auto pixels = bitmap.pixels();
	// Rows that follow each other without a gap go in one write.
	if (pitch == bitmap.stride && row_bytes == pitch) {
		process.write_memory(address, pixels.first(size_t(pitch) * bitmap.height));
		return;
	}
	for (uint32_t row = 0; row < bitmap.height; ++row)
		process.write_memory(address + uint64_t(row) * pitch, pixels.subspan(size_t(row) * bitmap.stride, row_bytes));
}

void NativeDesktop::flush_drawn_memory()
{
	for (const auto &[handle, memory] : drawn_memory)
		if (const auto *bitmap = objects.bitmap(handle))
			memory.give(process, *bitmap);
}
