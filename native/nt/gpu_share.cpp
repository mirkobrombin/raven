#include "gpu_share.h"

#include <fcntl.h>
#include <map>
#include <unistd.h>

namespace raven {

namespace {

// Global numbers step by 0x40 from 0x40000002 as Windows hands them out; a number stays with its resource until the resource is gone.
std::mutex globals_lock;
std::map<uint32_t, std::weak_ptr<GpuShare>> globals;
uint32_t next_global = 0x40000002;

}

GpuShare::GpuShare(int descriptor) : descriptor(descriptor) {}

GpuShare::~GpuShare()
{
	if (number) {
		const std::lock_guard hold(globals_lock);
		globals.erase(number);
	}
	if (descriptor >= 0)
		::close(descriptor);
}

int GpuShare::duplicate() const
{
	return descriptor < 0 ? -1 : ::fcntl(descriptor, F_DUPFD_CLOEXEC, 0);
}

std::vector<uint8_t> GpuShare::runtime_data() const
{
	const std::lock_guard hold(lock);
	return data;
}

void GpuShare::set_runtime_data(std::vector<uint8_t> bytes)
{
	const std::lock_guard hold(lock);
	data = std::move(bytes);
}

uint32_t GpuShare::global()
{
	const std::lock_guard hold(lock);
	if (number)
		return number;
	const std::lock_guard hold_globals(globals_lock);
	// A number wraps around past the last one a 31-bit value holds, past those still in use.
	do {
		number = next_global;
		next_global = next_global >= 0x7fffffc2u ? 0x40000002 : next_global + 0x40;
	} while (globals.contains(number));
	globals[number] = weak_from_this();
	return number;
}

std::shared_ptr<GpuShare> global_gpu_share(uint32_t number)
{
	const std::lock_guard hold(globals_lock);
	const auto found = globals.find(number);
	return found == globals.end() ? nullptr : found->second.lock();
}

}
