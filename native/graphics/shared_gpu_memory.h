#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

namespace raven {

class NativeProcess;
struct GpuMapping { uint64_t address, base; };
struct KeptDescriptors;

// Of NVIDIA's descriptors only the one in `kept` whose mapping holds the range is tried.
std::optional<GpuMapping> map_gpu_memory(NativeProcess &process, void *host, size_t size, const KeptDescriptors *kept = nullptr);

// Runs `map` and keeps open, until it is destroyed, a copy of each descriptor the calling thread mapped shared in it, with the range it
// mapped, for map_gpu_memory to find. NVIDIA's driver maps each allocation through a descriptor that it closes at once, and only that open
// description maps the same memory again.
struct KeptDescriptors {
	explicit KeptDescriptors(const std::function<void()> &map);
	~KeptDescriptors();
	KeptDescriptors(const KeptDescriptors &) = delete;
	KeptDescriptors &operator=(const KeptDescriptors &) = delete;
	struct Mapping { int descriptor; uint64_t address, length; };
	std::array<Mapping, 4> mappings{};
	size_t count = 0;
};

}
