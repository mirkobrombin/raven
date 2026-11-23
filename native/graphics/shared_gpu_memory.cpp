#include "shared_gpu_memory.h"
#include "cpu/native_cpu.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <vector>

namespace raven {

namespace {

thread_local KeptDescriptors *keeping = nullptr;

bool drm_node(const struct stat &status)
{
	return S_ISCHR(status.st_mode) && major(status.st_rdev) == 226;
}

// NVIDIA's driver maps through its own nodes, /dev/nvidiactl and /dev/nvidia0, one open description for each mapping.
bool nvidia_node(const struct stat &status)
{
	return S_ISCHR(status.st_mode) && major(status.st_rdev) == 195;
}

}

std::optional<GpuMapping> map_gpu_memory(NativeProcess &process, void *host, size_t size, const KeptDescriptors *kept)
{
	const uint64_t address = reinterpret_cast<uintptr_t>(host);
	if (!size || size > UINT64_MAX - address)
		return std::nullopt;
	std::ifstream maps("/proc/self/maps");
	std::string line;
	uint64_t first = 0, backing = 0, inode = 0, last_of = 0;
	unsigned device_major = 0, device_minor = 0;
	bool found = false, drm = false, node = false, nvidia = false;
	while (std::getline(maps, line)) {
		uint64_t last = 0;
		char access[5]{};
		int path = 0;
		if (std::sscanf(line.c_str(), "%" SCNx64 "-%" SCNx64 " %4s %" SCNx64 " %x:%x %" SCNu64 " %n",
			&first, &last, access, &backing, &device_major, &device_minor, &inode, &path) != 7 ||
			first > address || last < address + size)
			continue;
		drm = path > 0 && std::string_view(line).substr(size_t(path)) == "anon_inode:i915.gem";
		if (std::string_view(access) != "rw-s" || (!drm && !inode))
			return std::nullopt;
		found = true;
		last_of = last;
		break;
	}
	if (!found)
		return std::nullopt;
	std::unique_ptr<DIR, int (*)(DIR *)> directory(opendir("/proc/self/fd"), closedir);
	if (!directory)
		return std::nullopt;
	// Many descriptions of one NVIDIA node share its inode, and each maps only the memory it was set up for. A kept mapping counts only
	// while a mapping of that inode spans exactly its range. No munmap or mremap is tracked, so that does not prove the driver did not
	// replace it with another one of the same range; of kept mappings of one range the last wins, as it replaced the earlier ones.
	int kept_descriptor = -1;
	for (size_t index = 0; kept && index < kept->count; ++index)
		if (const auto &mapping = kept->mappings[index];
			mapping.address == first && ((mapping.address + mapping.length + 4095) & ~uint64_t(4095)) == last_of)
			kept_descriptor = mapping.descriptor;
	std::optional<dev_t> device;
	std::vector<int> candidates;
	while (auto *entry = readdir(directory.get())) {
		char *end = nullptr;
		const auto number = std::strtol(entry->d_name, &end, 10);
		if (*end || number < 0 || number > INT32_MAX)
			continue;
		struct stat status{};
		if (fstat(int(number), &status) != 0)
			continue;
		if (drm) {
			if (!drm_node(status))
				continue;
			// DRM offsets belong to the open file description. Multiple nodes leave the owner ambiguous.
			if (device && *device != status.st_rdev)
				return std::nullopt;
			device = status.st_rdev;
		} else if ((!S_ISREG(status.st_mode) && !drm_node(status) && !nvidia_node(status)) || status.st_dev != makedev(device_major, device_minor) || status.st_ino != inode) {
			continue;
		} else {
			// Other DRM drivers, amdgpu among them, map through the device node itself. Its offsets too belong to one open description of
			// it, and only that one maps them in the trial below.
			nvidia = nvidia_node(status);
			node = drm_node(status) || nvidia;
			if (nvidia && int(number) != kept_descriptor)
				continue;
		}
		candidates.push_back(int(number));
	}
	// The node finds an object only by the offset of its first page, so the guest's view starts where the driver's own mapping does.
	const uint64_t from = node ? first : address & ~uint64_t(4095), delta = address - from;
	if (backing > UINT64_MAX - (from - first) || size > SIZE_MAX - delta - 4095)
		return std::nullopt;
	const uint64_t offset = backing + (from - first);
	// It also checks a mapping against the one it set up, so the guest's view spans the driver's whole mapping.
	const size_t length = nvidia ? size_t(last_of - first) : (size + size_t(delta) + 4095) & ~size_t(4095);
	if (offset > INT64_MAX || length > INT64_MAX - offset)
		return std::nullopt;
	for (const auto candidate : candidates) {
		const int file = fcntl(candidate, F_DUPFD_CLOEXEC, 0);
		if (file < 0)
			continue;
		struct stat status{};
		// A device node has no size to check the range against; the driver refuses a range its object does not cover.
		if (fstat(file, &status) != 0 || (drm ? !drm_node(status) || !device || status.st_rdev != *device :
			status.st_dev != makedev(device_major, device_minor) || status.st_ino != inode || (!drm_node(status) && !nvidia_node(status) && (!S_ISREG(status.st_mode) ||
			status.st_size < 0 || offset > uint64_t(status.st_size) || length > uint64_t(status.st_size) - offset)))) {
			close(file);
			continue;
		}
		void *alias = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, file, off_t(offset));
		if (alias == MAP_FAILED) {
			close(file);
			continue;
		}
		munmap(alias, length);
		try {
			// An x86 guest without room for the whole view below 4 GiB gets a shadow of its own range instead.
			const auto base = process.map_descriptor(file, length, offset, true);
			close(file);
			if (!base)
				return std::nullopt;
			return GpuMapping{base + delta, base};
		} catch (...) {
			close(file);
			throw;
		}
	}
	return std::nullopt;
}

KeptDescriptors::KeptDescriptors(const std::function<void()> &map)
{
	keeping = this;
	struct Stop { ~Stop() { keeping = nullptr; } } stop;
	map();
}

KeptDescriptors::~KeptDescriptors()
{
	for (size_t index = 0; index < count; ++index)
		close(mappings[index].descriptor);
}

}

namespace {

using Map = void *(*)(void *, size_t, int, int, int, off_t);

void *keep(void *mapped, size_t length, int flags, int descriptor)
{
	auto *kept = raven::keeping;
	if (kept && mapped != MAP_FAILED && descriptor >= 0 && (flags & MAP_SHARED) && kept->count < kept->mappings.size())
		if (const int copy = fcntl(descriptor, F_DUPFD_CLOEXEC, 0); copy >= 0)
			kept->mappings[kept->count++] = {copy, reinterpret_cast<uintptr_t>(mapped), length};
	return mapped;
}

}

// The runtime exports these definitions, so the Vulkan driver's mappings pass here too before the C library's.
extern "C" void *mmap(void *address, size_t length, int protection, int flags, int descriptor, off_t offset) noexcept
{
	static const auto next = reinterpret_cast<Map>(dlsym(RTLD_NEXT, "mmap"));
	return keep(next(address, length, protection, flags, descriptor, offset), length, flags, descriptor);
}

extern "C" void *mmap64(void *address, size_t length, int protection, int flags, int descriptor, off_t offset) noexcept
{
	static const auto next = reinterpret_cast<Map>(dlsym(RTLD_NEXT, "mmap64"));
	return keep(next(address, length, protection, flags, descriptor, offset), length, flags, descriptor);
}
