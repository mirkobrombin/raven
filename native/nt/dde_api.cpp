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
	{
		const auto held = owner.references.find(handle);
		if (held == owner.references.end())
			return false;
		if (--held->second == 0)
			owner.references.erase(held);
		const auto entry = handles.find(handle);
		if (--entry->second.references == 0) {
			by_name.erase(key(entry->second.text));
			handles.erase(entry);
		}
		return true;
	}
};

}

// The DDE Management Library of user32: instances, string handles and service names, as Microsoft documents them. A server that
// registers its name works; nothing else in the process or outside it can open a conversation with it yet, so DdeConnect and the
// transaction functions are not served here.
void register_dde_api(ApiRegistry &registry, KernelContext &context)
{
	const auto dde = std::make_shared<Dde>();

	for (const bool wide : {true, false})
		registry.add(wide ? "DdeInitializeW" : "DdeInitializeA", 4, [dde](ApiCall &call) {
			if (!call[0] || call[3]) {
				call.ret(dmlerr_invalidparameter);
				return;
			}
			const uint32_t id = call.load<uint32_t>(call[0]);
			// A nonzero identifier asks to initialize that instance again, with new flags.
			if (id) {
				Instance *instance = dde->instance(id);
				if (!instance) {
					call.ret(dmlerr_invalidparameter);
					return;
				}
				instance->callback = call[1];
				instance->flags = call.u32(2);
				call.ret(dmlerr_no_error);
				return;
			}
			const uint32_t created = dde->next_instance++;
			Instance &instance = dde->instances[created];
			instance.callback = call[1];
			instance.flags = call.u32(2);
			call.store<uint32_t>(call[0], created);
			call.ret(dmlerr_no_error);
		});

	registry.add("DdeUninitialize", 1, [dde](ApiCall &call) {
		const auto found = dde->instances.find(call.u32(0));
		if (found == dde->instances.end()) {
			call.ret(0);
			return;
		}
		while (!found->second.references.empty())
			dde->release(found->second, found->second.references.begin()->first);
		dde->instances.erase(found);
		call.ret(1);
	});

	// The instance's last error, which is then cleared.
	registry.add("DdeGetLastError", 1, [dde](ApiCall &call) {
		Instance *instance = dde->instance(call.u32(0));
		if (!instance) {
			call.ret(dmlerr_invalidparameter);
			return;
		}
		call.ret(instance->error);
		instance->error = dmlerr_no_error;
	});

	// The code page names how the string is given: CP_WINUNICODE as UTF-16, CP_WINANSI in the process's ANSI code page; the A and W
	// forms default to their own.
	for (const bool wide : {true, false})
		registry.add(wide ? "DdeCreateStringHandleW" : "DdeCreateStringHandleA", 3, [dde, &context, wide](ApiCall &call) {
			Instance *instance = dde->instance(call.u32(0));
			if (!instance) {
				call.ret(0);
				return;
			}
			const uint32_t code_page = call.u32(2);
			const bool unicode = code_page == cp_winunicode || (wide && code_page != cp_winansi);
			const auto text = !call[1] ? std::u16string() : unicode ? call.wide(call[1], 256) :
				from_ansi(call.narrow(call[1], 256), context.launch.ansi_code_page);
			if (text.empty() || text.size() > 255) {
				instance->error = dmlerr_invalidparameter;
				call.ret(0);
				return;
			}
			const uint64_t handle = dde->take(*instance, text);
			if (!handle)
				instance->error = dmlerr_sys_error;
			call.ret(handle);
