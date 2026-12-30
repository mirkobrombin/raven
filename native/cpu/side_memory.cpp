#include "cpu/side_memory.h"

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <string>
#include <sys/uio.h>
#include <unistd.h>

namespace raven {

bool side_memory_open(pid_t task, uint64_t address, size_t size, bool writing)
{
	if (!address || size > UINT64_MAX - address)
		return false;
	std::ifstream maps("/proc/" + std::to_string(task) + "/maps");
	const uint64_t end = address + size;
	// The kernel lists the mappings by address.
	for (std::string line; address < end && std::getline(maps, line);) {
		uint64_t first = 0, last = 0;
		char rights[5]{};
		if (std::sscanf(line.c_str(), "%" SCNx64 "-%" SCNx64 " %4s", &first, &last, rights) != 3)
			return false;
		if (last <= address)
			continue;
		if (first > address || rights[0] != 'r' || (writing && rights[1] != 'w'))
			return false;
		address = last;
	}
	return address >= end;
}

static bool copy(pid_t task, uint64_t address, uint8_t *bytes, size_t size, bool writing)
{
	if (!side_memory_open(task, address, size, writing))
		return false;
	size_t offset = 0;
	while (offset < size) {
		const iovec local{bytes + offset, size - offset};
		const iovec remote{reinterpret_cast<void *>(address + offset), size - offset};
		const auto copied = writing ? ::process_vm_writev(task, &local, 1, &remote, 1, 0) : ::process_vm_readv(task, &local, 1, &remote, 1, 0);
		if (copied < 0 && errno == EINTR)
			continue;
		if (copied <= 0)
			break;
		offset += size_t(copied);
	}
	if (offset == size)
		return true;
	// Memory of a graphics card has no pages the calls above can take: its driver copies it for the task's memory file.
	const int memory = ::open(("/proc/" + std::to_string(task) + "/mem").c_str(), (writing ? O_WRONLY : O_RDONLY) | O_CLOEXEC);
	if (memory < 0)
		return false;
	while (offset < size) {
		const auto at = off_t(address + offset);
		const auto copied = writing ? ::pwrite(memory, bytes + offset, size - offset, at) : ::pread(memory, bytes + offset, size - offset, at);
		if (copied < 0 && errno == EINTR)
			continue;
		if (copied <= 0)
			break;
		offset += size_t(copied);
	}
	::close(memory);
	return offset == size;
}

bool read_side_memory(pid_t task, uint64_t address, void *into, size_t size)
{
	return copy(task, address, static_cast<uint8_t *>(into), size, false);
}

bool write_side_memory(pid_t task, uint64_t address, const void *from, size_t size)
{
	return copy(task, address, const_cast<uint8_t *>(static_cast<const uint8_t *>(from)), size, true);
}

}
