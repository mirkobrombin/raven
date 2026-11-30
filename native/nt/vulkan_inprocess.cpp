#include "nt/vulkan_inprocess.h"

#include "cpu/linux_reach.h"
#include "graphics/vulkan_inprocess.h"

#include <cstring>
#include <map>
#include <stdexcept>
#include <vector>

namespace raven {

size_t place_vulkan_in_guest(NativeProcess &process, PEModule &provider, const std::filesystem::path &library)
{
	// The first thread binds on its first call; the others are bound as they start (NativeProcess::new_thread). Without a selector the
	// program's Vulkan calls stay with the runtime's bridge.
	if (!process.linux_side() || !process.bind_linux_thread(process.context().registers.gs_base, process.save_thread(false).task))
		return 0;
	LinuxReach reach(process);
	const uint64_t handle = reach.open(library.string());
	const uint64_t start = handle ? reach.symbol(handle, "raven_vulkan_inprocess") : 0;
	if (!start)
		throw std::runtime_error("the guest could not load " + library.string() + ": " + reach.error());
	raven_vulkan_inprocess record{RAVEN_VULKAN_INPROCESS_VERSION, process.linux_side(), 0, 0, 0, {}};
	// The doors stay the traps they are; the library calls them at their exports.
	static constexpr const char *door_names[RAVEN_VULKAN_DOORS] = RAVEN_VULKAN_DOOR_NAMES;
	std::map<std::string_view, size_t> doors;
	for (size_t index = 0; index < RAVEN_VULKAN_DOORS; ++index)
		doors.emplace(door_names[index], index);
	for (const auto &symbol : provider.exports)
		if (!symbol.names.empty() && doors.contains(symbol.names.front()))
			record.doors[doors.at(symbol.names.front())] = provider.loaded.base() + symbol.address;
	reach.put(reach.records(), &record, sizeof record);
	if (!reach.unix_call(start, reach.records()) || !process.read_alone(reach.records(), &record, sizeof record) || !record.count ||
		record.count > 8192)
		throw std::runtime_error("the guest's Vulkan library found no Vulkan loader");
	std::vector<uint64_t> names(record.count), entries(record.count);
	if (!process.read_alone(record.names, names.data(), names.size() * 8) || !process.read_alone(record.entries, entries.data(),
		entries.size() * 8))
		throw std::runtime_error("cannot read the guest's Vulkan commands");
	std::map<std::string, uint64_t> by_name;
	for (size_t index = 0; index < names.size(); ++index)
		by_name.emplace(reach.string(names[index]), entries[index]);

	// Each export's stub jumps to its entry, written through the host's view of the image, which the guest maps shared. A command the
	// Linux driver has no name for, as the Win32 surface ones, fails as a missing extension does: mov eax, VK_ERROR_EXTENSION_NOT_PRESENT;
	// ret.
	const auto image = provider.loaded.data();
	size_t placed = 0;
	for (const auto &symbol : provider.exports) {
		if (symbol.names.empty() || doors.contains(symbol.names.front()))
			continue;
		const auto found = by_name.find(symbol.names.front());
		const std::vector<uint8_t> code = found != by_name.end() ? LinuxReach::jump(found->second)
			: std::vector<uint8_t>{0xb8, 0xf9, 0xff, 0xff, 0xff, 0xc3};
		if (symbol.address + code.size() > image.size())
			throw std::runtime_error("a vulkan-1.dll export lies outside its image");
		std::memcpy(image.data() + symbol.address, code.data(), code.size());
		placed += found != by_name.end();
	}
	return placed;
}

}
