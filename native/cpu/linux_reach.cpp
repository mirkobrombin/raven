#include "cpu/linux_reach.h"

#include <cstdio>
#include <stdexcept>
#include <string>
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
	const auto result = process.active() ? process.callback(entry, words, std::chrono::seconds(20)) :
		process.call(entry, words, std::chrono::seconds(20));
	if (result.stop != NativeStop::returned) {
		char described[160];
		std::snprintf(described, sizeof described, " (stop %d, value %#llx at %#llx, signal %d, fault at %#llx)", int(result.stop),
			(unsigned long long)result.value, (unsigned long long)result.instruction, result.signal,
			(unsigned long long)result.fault_address);
		throw std::runtime_error(std::string("a call into the guest's Linux side did not return") + described);
	}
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

void LinuxReach::put(uint64_t at, const void *bytes, size_t size)
{
	process.write_memory(at, std::span(static_cast<const uint8_t *>(bytes), size));
}

// The records of open_library and find_symbol (see linux_side.h) lie at 2048 of the records' page, the name at 3072.
uint64_t LinuxReach::named(uint64_t function, std::initializer_list<uint64_t> words, const std::string &name)
{
	const uint64_t record = records() + 2048, text = records() + 3072;
	if (name.size() >= 1024)
		throw std::runtime_error("Linux side name too long");
	put(text, name.c_str(), name.size() + 1);
	std::vector<uint64_t> fields(words);
	fields.push_back(text);
	put(record, fields.data(), fields.size() * 8);
	return unix_call(function, record);
}

uint64_t LinuxReach::open(const std::string &name)
{
	return named(linux_side.open_library, {}, name);
}

uint64_t LinuxReach::symbol(uint64_t library, const std::string &name)
{
	return named(linux_side.find_symbol, {library}, name);
}

std::string LinuxReach::error()
{
	const uint64_t function = symbol(0, "dlerror");
	const uint64_t text = function ? unix_call(function, 0) : 0;
	return text ? string(text) : std::string();
}

std::string LinuxReach::string(uint64_t address)
{
	char text[256]{};
	if (!process.read_alone(address, text, sizeof text - 1))
		throw std::runtime_error("cannot read a string of the guest's Linux side");
	return text;
}

}
