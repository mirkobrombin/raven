#include "cpu/linux_reach.h"

#include <stdexcept>
#include <sys/mman.h>
#include <vector>

namespace raven {

std::vector<uint8_t> LinuxReach::jump(uint64_t target)
{
	std::vector<uint8_t> code{0x48, 0xb8};
	for (int shift = 0; shift < 64; shift += 8)
		code.push_back(uint8_t(target >> shift));
	code.insert(code.end(), {0xff, 0xe0});
	return code;
}

LinuxReach::LinuxReach(NativeProcess &process) : process(process)
{
	if (!process.linux_side() || !process.read_alone(process.linux_side(), &linux_side, sizeof linux_side) ||
		linux_side.version != RAVEN_LINUX_SIDE_VERSION)
		throw std::runtime_error("the guest has no Linux side of this version");
	page = process.map_memory(8192, PROT_READ | PROT_WRITE);
	process.write_memory(page, jump(linux_side.bind_thread));
	process.write_memory(page + 0x10, jump(linux_side.unix_call));
	process.protect_memory(page, 4096, PROT_READ | PROT_EXEC);
}

LinuxReach::~LinuxReach()
{
	try {
		process.unmap_memory(page);
	} catch (...) {
	}
}

uint64_t LinuxReach::call(uint64_t entry, std::initializer_list<uint64_t> arguments)
{
	const std::vector<uint64_t> words(arguments);
	const auto result = process.call(entry, words, std::chrono::seconds(20));
	if (result.stop != NativeStop::returned)
		throw std::runtime_error("a call into the guest's Linux side did not return");
	return result.value;
}

uint64_t LinuxReach::bind_thread(uint64_t selector)
{
	return call(page, {selector});
}

uint64_t LinuxReach::unix_call(uint64_t function, uint64_t record)
{
	return call(page + 0x10, {function, record});
}

}
