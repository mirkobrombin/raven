#include "kernel_context.h"
#include "pe/resources.h"
#include "text.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

// EnumResourceTypes, EnumResourceNames and EnumResourceLanguages: what a module's resource directory holds, handed to the program's routine.

namespace raven {

namespace {

constexpr uint32_t error_no_resources = 1812, error_type_not_found = 1813, error_name_not_found = 1814, error_stopped = 15106;

// A type or name as a program passes it: an identifier, a string, or an identifier written as "#123". Strings are upper case in the directory.
ResourceKey key_of(ApiCall &call, uint64_t value, bool wide)
{
	if (value < 0x10000)
		return uint32_t(value);
	auto text = wide ? call.wide(value, 256) : from_ansi(call.narrow(value, 256), 1252);
	if (text.size() > 1 && text[0] == u'#' && text.find_first_not_of(u"0123456789", 1) == std::u16string::npos) {
		uint32_t number = 0;
		for (const auto digit : text.substr(1, 6))
			number = number * 10 + uint32_t(digit - u'0');
		return number;
	}
	for (auto &character : text)
		if (character >= u'a' && character <= u'z')
			character = char16_t(character - 32);
	return text;
}

struct ResourceList {
	uint64_t base;
	std::vector<PEResource> resources;
};

// The resources of the module, or of the program without one; the error is set when it has none.
std::optional<ResourceList> resources_of(KernelContext &context, ApiCall &call)
{
	const uint64_t base = call[0] ? call[0] : context.entry.loaded.base();
	const auto module = std::find_if(context.modules.all().begin(), context.modules.all().end(),
		[base](const auto &item) { return item.second->loaded.base() == base; });
	if (module == context.modules.all().end() || !module->second->image.directories[2].address) {
		call.fail(error_no_resources);
		return std::nullopt;
	}
	const auto directory = module->second->image.directories[2];
	const auto bytes = call.read(base + directory.address, directory.size);
	return ResourceList{base, read_resources(directory, bytes, module->second->image.image_size)};
}

// Hands the routine the module, the words before the key, the key itself and the program's parameter; an identifier goes as it is and a
// string in memory that lasts for the call. True until the routine answers FALSE.
bool hand_over(KernelContext &context, ApiCall &call, uint64_t routine, std::vector<uint64_t> words, const ResourceKey &key, bool wide, uint64_t parameter)
{
	uint64_t text = 0;
	if (const auto *number = std::get_if<uint32_t>(&key)) {
		words.push_back(*number);
	} else {
		const auto &string = std::get<std::u16string>(key);
		std::vector<uint8_t> bytes((string.size() + 1) * 2);
		if (wide) {
			std::memcpy(bytes.data(), string.data(), string.size() * 2);
		} else {
			const auto narrow = to_ansi(string, 1252);
			bytes.assign(narrow.begin(), narrow.end());
			bytes.push_back(0);
		}
		text = context.allocator.allocate(bytes.size());
		call.write(text, bytes);
		words.push_back(text);
	}
	words.push_back(parameter);
	const auto result = context.call(routine, words);
	if (result.stop != NativeStop::returned)
		throw result;
	if (text)
		context.allocator.release(text);
	return uint32_t(result.value) != 0;
}

// The routine that answers FALSE ends the enumeration, which then fails too.
void finish(ApiCall &call, bool stopped)
{
	if (stopped)
		call.fail(error_stopped);
	else
		call.ret(1);
}
