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

void NativeDesktop::register_memory_dc(ApiRegistry &registry)
{
	// The memory, its format, columns, rows and bytes from one row to the next, a context to be like, the colours of an indexed format, and
	// the context and the bitmap that are made.
	registry.add("D3DKMTCreateDCFromMemory", 1, [this](ApiCall &call) {
		constexpr uint32_t colours = 256, most = 16384;
		if (!call[0])
			return call.ret(invalid_parameter);
		const Fields at(call.pointer_width());
		const auto word = [&](size_t index) { return call.load<uint32_t>(call[0] + at.width + index * 4); };
		const uint64_t memory = call.load_pointer(call[0]), like = call.load_pointer(call[0] + at.context()), table = call.load_pointer(call[0] + at.colours());
		const uint32_t width = word(1), height = word(2), pitch = word(3);
		const auto format = std::find_if(std::begin(formats), std::end(formats), [&](const auto &one) { return one.format == word(0); });
		if (!memory || memory % 4 || format == std::end(formats) || !width || !height || width > most || height > most || !objects.dc(like))
			return call.ret(invalid_parameter);
		const uint32_t row_bytes = width * format->bits / 8;
		std::vector<uint32_t> palette;
		if (format->bits == 8) {
			palette.resize(colours);
			// PALETTEENTRY has red first, as a COLORREF does.
			for (uint32_t index = 0; table && index < colours; ++index)
				palette[index] = call.load<uint32_t>(table + index * 4) & 0xffffff;
		}
		const auto context = create_dc(like);
		const auto handle = context ? allocate_dib(width, height, format->bits, true, std::move(palette)) : 0;
		if (!handle) {
			if (context)
				delete_dc(context);
			return call.ret(no_memory);
		}
		auto &bitmap = *objects.bitmap(handle);
		bitmap.masks = format->masks;
		const DrawnMemory drawn{memory, pitch, row_bytes};
		drawn.take(process, bitmap);
		drawn_memory.insert_or_assign(handle, drawn);
		select(context, handle);
		call.store_pointer(call[0] + at.made_context(), context);
		call.store_pointer(call[0] + at.made_bitmap(), handle);
		call.ret(success);
	});
	registry.add("D3DKMTDestroyDCFromMemory", 1, [this](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		const uint64_t context = call.load_pointer(call[0]), handle = call.load_pointer(call[0] + call.pointer_width());
		const auto found = drawn_memory.find(handle);
		const auto *bitmap = objects.bitmap(handle);
		if (found == drawn_memory.end() || !bitmap || !objects.dc(context))
			return call.ret(invalid_parameter);
		found->second.give(process, *bitmap);
		drawn_memory.erase(found);
		delete_dc(context);
		delete_bitmap(handle);
		call.ret(success);
	});
}

}
