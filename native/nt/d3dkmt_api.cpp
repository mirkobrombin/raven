#include "gpu_share.h"
#include "kernel_context.h"
#include "system_exports.h"

#include <map>
#include <memory>
#include <string_view>
#include <vector>

namespace raven {

namespace {

constexpr uint32_t success = 0, invalid_parameter = 0xc000000d, not_supported = 0xc00000bb;

// The process's local D3DKMT handles: adapters, the devices made on them, and the resources and allocations those devices opened.
struct Local {
	enum class Kind { adapter, device, resource, allocation } kind;
	uint32_t owner = 0;
	std::shared_ptr<GpuShare> share;
};

struct Locals {
	std::map<uint32_t, Local> table;
	uint32_t next = 0x40000040;

	uint32_t add(Local local)
	{
		while (table.contains(next) || !next)
			next = next >= 0x7fffffc0u ? 0x40000040 : next + 0x40;
		table.emplace(next, std::move(local));
		return next;
	}
	Local *find(uint32_t handle, Local::Kind kind)
	{
		const auto found = table.find(handle);
		return found != table.end() && found->second.kind == kind ? &found->second : nullptr;
	}
	// Forgets a handle and everything it owns.
	void erase(uint32_t handle)
	{
		table.erase(handle);
		std::vector<uint32_t> owned;
		for (const auto &[value, local] : table)
			if (local.owner == handle)
				owned.push_back(value);
		for (const auto value : owned)
			erase(value);
	}
};

}

void register_d3dkmt_api(ApiRegistry &registry, KernelContext &context)
{
	auto locals = std::make_shared<Locals>();
	// D3DKMTOpenAdapterFromLuid and D3DKMTCloseAdapter: there is one adapter behind the host's devices, whatever its LUID.
	registry.add("D3DKMTOpenAdapterFromLuid", 1, [locals](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		call.store<uint32_t>(call[0] + 8, locals->add({Local::Kind::adapter, 0, nullptr}));
		call.ret(success);
	});
	registry.add("D3DKMTCloseAdapter", 1, [locals](ApiCall &call) {
		const uint32_t adapter = call[0] ? call.load<uint32_t>(call[0]) : 0;
		if (!locals->find(adapter, Local::Kind::adapter))
			return call.ret(invalid_parameter);
		locals->erase(adapter);
		call.ret(success);
	});
	registry.add("D3DKMTCreateDevice", 1, [locals](ApiCall &call) {
		const uint32_t adapter = call[0] ? call.load<uint32_t>(call[0]) : 0;
		if (!locals->find(adapter, Local::Kind::adapter))
			return call.ret(invalid_parameter);
		call.store<uint32_t>(call[0] + call.pointer_width() + 4, locals->add({Local::Kind::device, adapter, nullptr}));
		call.ret(success);
	});
	registry.add("D3DKMTDestroyDevice", 1, [locals](ApiCall &call) {
		const uint32_t device = call[0] ? call.load<uint32_t>(call[0]) : 0;
		if (!locals->find(device, Local::Kind::device))
			return call.ret(invalid_parameter);
		locals->erase(device);
		call.ret(success);
	});
	(void)context;
	// The display driver thunks Raven has no kernel graphics behind report that the request is not supported, and programs that probe
	// them (to size video memory, for instance) fall back to what the graphics API reports. Each takes one pointer to its parameters.
	for (const auto name : system_export_names("gdi32.dll"))
		if (name.starts_with("D3DKMT") && !registry.has(name))
			registry.add(name, 1, [](ApiCall &call) { call.ret(not_supported); });
}

}
