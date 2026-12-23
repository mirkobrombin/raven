#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <map>
#include <memory>
#include <set>

namespace raven {

namespace {

constexpr uint32_t dmlerr_no_error = 0, dmlerr_dll_usage = 0x4004, dmlerr_invalidparameter = 0x4006, dmlerr_sys_error = 0x400f;
constexpr uint32_t appcmd_clientonly = 0x10;
constexpr uint32_t dns_register = 1, dns_unregister = 2;
constexpr uint32_t cp_winansi = 1004, cp_winunicode = 1200;

// An instance of the DDEML in this process: what DdeInitialize was given, the error DdeGetLastError reports next, the references it
// holds on string handles and the service names it registered.
struct Instance {
	uint64_t callback = 0;
	uint32_t flags = 0;
	uint32_t error = dmlerr_no_error;
	std::map<uint64_t, uint32_t> references;
	std::set<uint64_t> services;
};

// The string handles of the process. Equal strings, in any case, share one handle while any instance holds a reference to it; the
// handles count from 0xc000, as atoms do.
struct StringHandle {
	std::u16string text;
	uint32_t references = 0;
};

struct Dde {
	std::map<uint32_t, Instance> instances;
	uint32_t next_instance = 0xdde0001;
	std::map<uint64_t, StringHandle> handles;
	std::map<std::u16string, uint64_t> by_name;

	Instance *instance(uint32_t id)
	{
		const auto found = instances.find(id);
		return found == instances.end() ? nullptr : &found->second;
	}
	static std::u16string key(std::u16string text)
	{
		for (auto &c : text)
			c = fold_case(c);
		return text;
	}
	// A reference of the instance to the handle of this text, made if no instance holds one; zero when the handles are used up.
	uint64_t take(Instance &owner, const std::u16string &text)
	{
		auto found = by_name.find(key(text));
		if (found == by_name.end()) {
			uint64_t free = 0xc000;
			for (const auto &[handle, entry] : handles) {
				if (handle != free)
					break;
				++free;
			}
			if (free > 0xffff)
				return 0;
			handles.emplace(free, StringHandle{text, 0});
			found = by_name.emplace(key(text), free).first;
		}
		keep(owner, found->second);
		return found->second;
	}
	void keep(Instance &owner, uint64_t handle)
	{
		++owner.references[handle];
		++handles.at(handle).references;
	}
	// Drops one of the instance's references; false when it holds none.
	bool release(Instance &owner, uint64_t handle)
