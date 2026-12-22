#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <cstring>

// The calls of dbghelp.dll on loaded images: their data directories and what is known of a module without symbol files.

namespace raven {

namespace {

constexpr uint32_t error_invalid_parameter = 87, error_module_not_found = 126, error_invalid_address = 487;

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.find(name)->second(inner);
	return inner.result;
}

// Where the headers of an image have what the calls below give, over the program's own memory.
class ImageHeaders {
public:
	ImageHeaders(ApiCall &call, uint64_t base) : call(call)
	{
		constexpr uint16_t dos = 0x5a4d;
		constexpr uint32_t portable = 0x4550;
		if (!base || call.load<uint16_t>(base) != dos)
			return;
		const auto at = base + call.load<uint32_t>(base + 0x3c);
		header = call.load<uint32_t>(at) == portable ? at : 0;
	}
	explicit operator bool() const { return header != 0; }
	uint32_t stamp() const { return call.load<uint32_t>(header + 8); }
	uint32_t image_size() const { return call.load<uint32_t>(optional() + 56); }
	uint32_t checksum() const { return call.load<uint32_t>(optional() + 64); }
	// The address and size of a directory; nothing for one the image does not have.
	std::pair<uint32_t, uint32_t> directory(uint32_t index) const
	{
		const uint64_t count = optional() + (wide() ? 108 : 92);
		if (index >= std::min(16U, call.load<uint32_t>(count)))
			return {};
		return {call.load<uint32_t>(count + 4 + index * 8), call.load<uint32_t>(count + 8 + index * 8)};
	}
	// The section an address is in, and how far into the file it is when the file is mapped as it is.
	struct Place {
		uint64_t section = 0;
		uint32_t file_offset = 0;
	};
	Place place(uint32_t address) const
	{
		constexpr uint64_t section_size = 40;
		const uint32_t sections = call.load<uint16_t>(header + 6);
		const uint64_t first = optional() + call.load<uint16_t>(header + 20);
		for (uint32_t index = 0; index < sections; ++index) {
			const uint64_t section = first + index * section_size;
			const uint32_t start = call.load<uint32_t>(section + 12), size = std::max(call.load<uint32_t>(section + 8), call.load<uint32_t>(section + 16));
			if (address >= start && address - start < size)
				return {section, call.load<uint32_t>(section + 20) + (address - start)};
		}
		// The headers are where the file has them.
		return {0, address};
	}

private:
	uint64_t optional() const { return header + 24; }
	bool wide() const { return call.load<uint16_t>(optional()) == 0x20b; }

	ApiCall &call;
	uint64_t header = 0;
};

void directory_data(ApiCall &call, uint64_t found_section)
{
	if (found_section)
		call.store_pointer(found_section, 0);
	const ImageHeaders image(call, call[0]);
	const auto [address, size] = image ? image.directory(call.u32(2) & 0xffff) : std::pair<uint32_t, uint32_t>();
	if (call[3])
		call.store<uint32_t>(call[3], size);
	if (!address) {
		call.fail(image ? 0 : error_invalid_parameter);
		return;
	}
	const auto [section, offset] = image.place(address);
	if (found_section)
		call.store_pointer(found_section, section);
	call.ret(call[0] + ((call.u32(1) & 0xff) ? address : offset));
}
