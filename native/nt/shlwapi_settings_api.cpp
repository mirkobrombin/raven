#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <cstring>

// The registry calls of shlwapi.dll: they open the key, read or write one value and close it, over the calls of advapi32.dll. The "US" ones
// look at the user's settings first and at the computer's after.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_invalid_parameter = 87, error_more_data = 234;
constexpr uint64_t current_user = 0x80000001, local_machine = 0x80000002;
constexpr uint32_t reg_sz = 1, reg_expand_sz = 2, reg_dword = 4;

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.find(name)->second(inner);
	return inner.result;
}

void register_values(ApiRegistry &registry, const std::string &letter)
{
	constexpr uint32_t any_type = 0xffff;
	// SHGetValue(key, path, name, type, data, size): text that names variables comes with their values.
	registry.add("SHGetValue" + letter, 6, [&registry, letter](ApiCall &call) {
		call.ret(serve(registry, call, "RegGetValue" + letter, {call[0], call[1], call[2], any_type, call[3], call[4], call[5]}));
	});
	const std::pair<const char *, const char *> same[] = {{"SHRegGetValue", "RegGetValue"}, {"SHSetValue", "RegSetKeyValue"}, {"SHDeleteValue", "RegDeleteKeyValue"},
		{"SHDeleteKey", "RegDeleteTree"}};
	const uint32_t counts[] = {7, 6, 3, 2};
	for (size_t index = 0; index < std::size(same); ++index)
		registry.add(same[index].first + letter, counts[index], [&registry, target = same[index].second + letter, count = counts[index]](ApiCall &call) {
			std::vector<uint64_t> arguments;
			for (size_t at = 0; at < count; ++at)
				arguments.push_back(call[at]);
			call.ret(serve(registry, call, target, std::move(arguments)));
		});
	registry.add("SHCopyKey" + letter, 4, [&registry, letter](ApiCall &call) { call.ret(serve(registry, call, "RegCopyTree" + letter, {call[0], call[1], call[2]})); });
	registry.add("SHQueryInfoKey" + letter, 5, [&registry, letter](ApiCall &call) {
		call.ret(serve(registry, call, "RegQueryInfoKey" + letter, {call[0], 0, 0, 0, call[1], call[2], 0, call[3], call[4], 0, 0, 0}));
	});
	registry.add("SHEnumKeyEx" + letter, 4, [&registry, letter](ApiCall &call) {
		call.ret(serve(registry, call, "RegEnumKeyEx" + letter, {call[0], call[1], call[2], call[3], 0, 0, 0, 0}));
	});
	registry.add("SHEnumValue" + letter, 7, [&registry, letter](ApiCall &call) {
		call.ret(serve(registry, call, "RegEnumValue" + letter, {call[0], call[1], call[2], call[3], 0, call[4], call[5], call[6]}));
	});
}

void register_paths(ApiRegistry &registry)
{
	constexpr uint32_t path_size = 260 * 2, text_types = 0x0006;
	registry.add("SHRegGetPathW", 5, [&registry](ApiCall &call) {
		const auto size = call.lend(std::vector<uint8_t>(4));
		call.store<uint32_t>(size, path_size);
		call.ret(serve(registry, call, "RegGetValueW", {call[0], call[1], call[2], text_types, 0, call[3], size}));
	});
	// A path under a folder with a variable of its own is kept with the variable's name.
	registry.add("SHRegSetPathW", 5, [&registry](ApiCall &call) {
		if (!call[3]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto shorter = call.lend(std::vector<uint8_t>(path_size));
		const bool changed = serve(registry, call, "PathUnExpandEnvStringsW", {call[3], shorter, path_size / 2}) != 0;
		const uint64_t text = changed ? shorter : call[3];
		call.ret(serve(registry, call, "RegSetKeyValueW", {call[0], call[1], call[2], changed ? reg_expand_sz : reg_sz, text, (call.wide(text).size() + 1) * 2}));
	});
}
