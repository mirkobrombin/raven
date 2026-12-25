#include "absent_imports.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>

namespace raven {

namespace {

constexpr uint32_t function_is_absent = 0x80000100;
// The parts of one function: its code, the two arguments of the exception, and the address of RaiseException.
constexpr size_t arguments_at = 32, target_at = 48, function_size = 64;

void put(std::vector<uint8_t> &bytes, size_t at, uint64_t value, size_t width)
{
	for (size_t index = 0; index < width; ++index)
		bytes[at + index] = uint8_t(value >> (index * 8));
}

void copy(std::vector<uint8_t> &bytes, size_t at, std::initializer_list<uint8_t> code)
{
	std::copy(code.begin(), code.end(), bytes.begin() + std::ptrdiff_t(at));
}

}

void place_absent_imports(ModuleSet &modules, NativeProcess &process, NativeMemory &memory)
{
	const auto absent = modules.take_absent_imports();
	if (absent.empty())
		return;
	std::map<std::pair<std::string, std::string>, size_t> functions;
	size_t text = 0;
	for (const auto &import : absent)
		if (functions.emplace(std::pair{import.library, import.name}, 0).second)
			text += import.library.size() + import.name.size() + 2;
	const size_t code = functions.size() * function_size;
	const auto block = memory.allocate(0, code + text, 0x3000, 0x40);
	if (block.status)
		throw std::runtime_error("no memory for the functions a system library lacks");
	const size_t width = absent.front().importer->image.is_64 ? 8 : 4;
	const uint64_t raise = modules.resolve({"kernel32.dll", "RaiseException", 0, false, 0});
	std::vector<uint8_t> bytes(code + text);
	size_t at = 0, end = code;
	const auto place_text = [&](const std::string &value) {
		std::copy(value.begin(), value.end(), bytes.begin() + std::ptrdiff_t(end));
		const uint64_t address = block.address + end;
		end += value.size() + 1;
		return address;
	};
	for (auto &[function, place] : functions) {
		place = at;
		const uint64_t arguments = block.address + at + arguments_at, target = block.address + at + target_at;
		// RaiseException(code, EXCEPTION_NONCONTINUABLE, 2, arguments), entered by a jump so that its caller is the program.
		if (width == 8) {
			copy(bytes, at, {0xb9, 0, 0, 0, 0, 0xba, 1, 0, 0, 0, 0x41, 0xb8, 2, 0, 0, 0, 0x4c, 0x8d, 0x0d, uint8_t(arguments_at - 23), 0, 0, 0,
				0xff, 0x25, uint8_t(target_at - 29), 0, 0, 0});
			put(bytes, at + 1, function_is_absent, 4);
		} else {
			copy(bytes, at, {0x58, 0x68, 0, 0, 0, 0, 0x6a, 2, 0x6a, 1, 0x68, 0, 0, 0, 0, 0x50, 0xff, 0x25});
			put(bytes, at + 2, arguments, 4);
			put(bytes, at + 11, function_is_absent, 4);
			put(bytes, at + 18, target, 4);
		}
		put(bytes, at + arguments_at, place_text(function.first), width);
		put(bytes, at + arguments_at + width, place_text(function.second), width);
		put(bytes, at + target_at, raise, width);
		at += function_size;
	}
	process.write_memory(block.address, bytes);
	const bool tell = std::getenv("RAVEN_TRACE_FAIL") || std::getenv("RAVEN_TRACE_API");
	for (const auto &import : absent) {
		std::vector<uint8_t> address(width);
		put(address, 0, block.address + functions.at({import.library, import.name}), width);
		// The import table may stand in a section the program only reads.
		const uint64_t slot = import.importer->loaded.base() + import.iat_address;
		try {
			process.write_memory(slot, address);
		} catch (const std::runtime_error &) {
			const auto open = memory.protect(slot, width, 0x04);
			process.write_memory(slot, address);
			if (!open.status)
				memory.protect(slot, width, open.previous);
		}
		if (tell)
			std::cerr << "raven: " << import.importer->name << " imports " << import.library << '!' << import.name << ", which the runtime lacks\n";
	}
}

std::string absent_function(NativeProcess &process, std::span<const uint8_t> record, size_t width)
{
	const auto word = [&](size_t at, size_t size) {
		uint64_t value = 0;
		std::memcpy(&value, record.data() + at, size);
		return value;
	};
	const auto text = [&](uint64_t address) {
		std::string value;
		for (char character; value.size() < 256 && (character = char(process.read_memory(address + value.size(), 1)[0]));)
			value += character;
		return value;
	};
	const size_t information = width == 8 ? 32 : 20;
	if (record.size() < information + 2 * width || word(0, 4) != function_is_absent || word(width == 8 ? 24 : 16, 4) != 2)
		return {};
	return text(word(information, width)) + "!" + text(word(information + width, width));
}

}
