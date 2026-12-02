#include "gpu_share.h"

#include <fcntl.h>
#include <unistd.h>

namespace raven {

GpuShare::GpuShare(int descriptor) : descriptor(descriptor) {}

GpuShare::~GpuShare()
{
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

}
