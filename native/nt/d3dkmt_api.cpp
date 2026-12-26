#include "gpu_share.h"
#include "kernel_context.h"
#include "system_exports.h"

#include <map>
#include <memory>
#include <string_view>
#include <vector>

namespace raven {

namespace {

constexpr uint32_t success = 0, invalid_handle = 0xc0000008, invalid_parameter = 0xc000000d, not_supported = 0xc00000bb, buffer_too_small = 0xc0000023;

// Offsets of a structure's fields, 'u' a four-byte value and 'p' a pointer, each at its natural alignment for the program's width.
std::vector<uint64_t> layout(std::string_view fields, size_t width)
{
	std::vector<uint64_t> at;
	uint64_t offset = 0;
	for (const char field : fields) {
		const uint64_t size = field == 'p' ? width : 4;
		offset = (offset + size - 1) / size * size;
		at.push_back(offset);
		offset += size;
	}
	return at;
}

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
	// D3DKMTEnumAdapters(count, sixteen D3DKMT_ADAPTERINFO) and D3DKMTEnumAdapters2(count, a pointer to them): the one adapter, with its
	// handle, its LUID, its one source and no preference for the regions of a present.
	const auto tell_adapter = [locals](ApiCall &call, uint64_t to) {
		call.store<uint32_t>(to, locals->add({Local::Kind::adapter, 0, nullptr}));
		call.store<uint32_t>(to + 4, uint32_t(gpu_adapter_luid));
		call.store<uint32_t>(to + 8, uint32_t(gpu_adapter_luid >> 32));
		call.store<uint32_t>(to + 12, 1);
		call.store<uint32_t>(to + 16, 0);
	};
	registry.add("D3DKMTEnumAdapters", 1, [tell_adapter](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		call.store<uint32_t>(call[0], 1);
		tell_adapter(call, call[0] + 4);
		call.ret(success);
	});
	registry.add("D3DKMTEnumAdapters2", 1, [tell_adapter](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		const uint64_t to = call.load_pointer(call[0] + call.pointer_width());
		const uint32_t room = call.load<uint32_t>(call[0]);
		call.store<uint32_t>(call[0], 1);
		if (to && !room)
			return call.ret(buffer_too_small);
		if (to)
			tell_adapter(call, to);
		call.ret(success);
	});
	registry.add("D3DKMTCloseAdapter", 1, [locals](ApiCall &call) {
		const uint32_t adapter = call[0] ? call.load<uint32_t>(call[0]) : 0;
		if (!locals->find(adapter, Local::Kind::adapter))
			return call.ret(invalid_parameter);
		locals->erase(adapter);
		call.ret(success);
	});
	// D3DKMTQueryAdapterInfo: hAdapter, the type, the caller's data and its size. The adapter's driver is a WDDM 2.7 one that renders and
	// displays and is never being updated; what else a driver tells of itself is not supported.
	registry.add("D3DKMTQueryAdapterInfo", 1, [locals](ApiCall &call) {
		constexpr uint32_t check_driver_update_status = 11, driver_version = 13, adapter_type = 15;
		constexpr uint32_t wddm_2_7 = 2700, renders_and_displays = 3;
		if (!call[0])
			return call.ret(invalid_parameter);
		const auto at = layout("uupu", call.pointer_width());
		const uint64_t data = call.load_pointer(call[0] + at[2]);
		const uint32_t type = call.load<uint32_t>(call[0] + at[1]), size = call.load<uint32_t>(call[0] + at[3]);
		if (!locals->find(call.load<uint32_t>(call[0]), Local::Kind::adapter))
			return call.ret(invalid_parameter);
		if (type != check_driver_update_status && type != driver_version && type != adapter_type)
			return call.ret(not_supported);
		if (!data || size != 4)
			return call.ret(invalid_parameter);
		call.store<uint32_t>(data, type == driver_version ? wddm_2_7 : type == adapter_type ? renders_and_displays : 0);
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
	// A resource a device opens, by its global number or by an NT handle: a local handle for it, owned by the device, one for its
	// allocation, owned by the resource, and the runtime's description of it when the caller has room for it.
	const auto open = [locals](ApiCall &call, const std::shared_ptr<GpuShare> &share, uint32_t device, uint64_t allocations,
		uint64_t data, uint32_t room, uint64_t resource_at) {
		if (!locals->find(device, Local::Kind::device))
			return invalid_parameter;
		if (!share)
			return invalid_handle;
		const auto bytes = share->runtime_data();
		if (data && room) {
			if (room < bytes.size())
				return invalid_parameter;
			call.write(data, bytes);
		}
		const uint32_t resource = locals->add({Local::Kind::resource, device, share});
		if (allocations)
			call.store<uint32_t>(allocations, locals->add({Local::Kind::allocation, resource, share}));
		call.store<uint32_t>(resource_at, resource);
		return success;
	};
	// D3DKMTOpenResource2(D3DKMT_OPENRESOURCE): hDevice, hGlobalShare, NumAllocations, the allocations, the runtime's data and its size,
	// the driver's data of the resource and its size, the driver's data of everything and its size, hResource.
	const auto open_global = [open](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		const auto at = layout("uuuppupupuu", call.pointer_width());
		const uint64_t p = call[0];
		call.ret(open(call, global_gpu_share(call.load<uint32_t>(p + at[1])), call.load<uint32_t>(p), call.load_pointer(p + at[3]),
			call.load_pointer(p + at[4]), call.load<uint32_t>(p + at[5]), p + at[10]));
	};
	registry.add("D3DKMTOpenResource", 1, open_global);
	registry.add("D3DKMTOpenResource2", 1, open_global);
	// D3DKMTOpenResourceFromNtHandle: hDevice, hNtHandle, NumAllocations, the allocations, the runtime's data size and data, the driver's
	// data size and data for the resource and for everything, hResource, then a keyed mutex and a synchronization object, which no
	// resource here bundles.
	registry.add("D3DKMTOpenResourceFromNtHandle", 1, [open, &context](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		const auto at = layout("upupupupupuupuu", call.pointer_width());
		const uint64_t p = call[0];
		const uint32_t status = open(call, context.objects.object_as<GpuShare>(call.load_pointer(p + at[1])), call.load<uint32_t>(p),
			call.load_pointer(p + at[3]), call.load_pointer(p + at[5]), call.load<uint32_t>(p + at[4]), p + at[10]);
		if (!status) {
			call.store<uint32_t>(p + at[11], 0);
			call.store<uint32_t>(p + at[14], 0);
		}
		call.ret(status);
	});
	// D3DKMTQueryResourceInfo and its NT handle form: the size of the runtime's data, and the data when the caller has room for it.
	const auto query = [](ApiCall &call, const std::shared_ptr<GpuShare> &share, const std::vector<uint64_t> &at) {
		if (!share)
			return call.ret(invalid_handle);
		const auto bytes = share->runtime_data();
		const uint64_t p = call[0], data = call.load_pointer(p + at[2]);
		if (data && call.load<uint32_t>(p + at[3]) >= bytes.size())
			call.write(data, bytes);
		call.store<uint32_t>(p + at[3], uint32_t(bytes.size()));
		call.store<uint32_t>(p + at[4], 0);
		call.store<uint32_t>(p + at[5], 0);
		call.store<uint32_t>(p + at[6], 1);
		call.ret(success);
	};
	registry.add("D3DKMTQueryResourceInfo", 1, [query](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		query(call, global_gpu_share(call.load<uint32_t>(call[0] + 4)), layout("uupuuuu", call.pointer_width()));
	});
	registry.add("D3DKMTQueryResourceInfoFromNtHandle", 1, [query, &context](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		const auto at = layout("uppuuuu", call.pointer_width());
		query(call, context.objects.object_as<GpuShare>(call.load_pointer(call[0] + at[1])), at);
	});
	// D3DKMTDestroyAllocation: hDevice, hResource, a list of allocations and its count. A resource goes with its allocations.
	registry.add("D3DKMTDestroyAllocation", 1, [locals](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		const auto at = layout("uupu", call.pointer_width());
		const uint64_t p = call[0], list = call.load_pointer(p + at[2]);
		const uint32_t resource = call.load<uint32_t>(p + 4), count = call.load<uint32_t>(p + at[3]);
		if (resource && !locals->find(resource, Local::Kind::resource))
			return call.ret(invalid_parameter);
		if (resource)
			locals->erase(resource);
		for (uint32_t index = 0; list && index < count && index < 4096; ++index)
			locals->erase(call.load<uint32_t>(list + index * 4));
		call.ret(success);
	});
	// D3DKMTEscape: hAdapter, hDevice, the type, flags, the driver's data and its size, hContext. The one escape served is the one that
	// keeps a runtime's description with a resource it shares (D3DKMT_ESCAPE_UPDATE_RESOURCE_WINE, with the resource in hContext).
	registry.add("D3DKMTEscape", 1, [locals](ApiCall &call) {
		if (!call[0])
			return call.ret(invalid_parameter);
		const auto at = layout("uuuupuu", call.pointer_width());
		const uint64_t p = call[0], data = call.load_pointer(p + at[4]);
		const uint32_t size = call.load<uint32_t>(p + at[5]);
		if (call.load<uint32_t>(p + 8) != 0x80000000u)
			return call.ret(not_supported);
		const auto *resource = locals->find(call.load<uint32_t>(p + at[6]), Local::Kind::resource);
		if (!resource || (size && !data) || size > 65536)
			return call.ret(invalid_parameter);
		resource->share->set_runtime_data(size ? call.read(data, size) : std::vector<uint8_t>{});
		call.ret(success);
	});
	// D3DKMTShareObjects(count, handles, attributes, access, handle out): an NT handle to a resource. A keyed mutex or a synchronization
	// object bundled with it, and a name for it, are not supported yet.
	registry.add("D3DKMTShareObjects", 5, [locals, &context](ApiCall &call) {
		const auto *resource = call.u32(0) == 1 && call[1] ? locals->find(call.load<uint32_t>(call[1]), Local::Kind::resource) : nullptr;
		if (!resource || !call[4])
			return call.ret(call.u32(0) == 1 ? invalid_parameter : not_supported);
		if (call[2] && call.load_pointer(call[2] + 2 * call.pointer_width()))
			return call.ret(not_supported);
		const auto made = context.objects.add_object(resource->share);
		if (made.status)
			return call.ret(made.status);
		if (call.u32(3))
			context.objects.set_access(made.value, call.u32(3) & 0x10000000 ? 0x1f0001 : call.u32(3));
		call.store_pointer(call[4], made.value);
		call.ret(success);
	});
	// The display driver thunks Raven has no kernel graphics behind report that the request is not supported, and programs that probe
	// them (to size video memory, for instance) fall back to what the graphics API reports. Each takes one pointer to its parameters.
	// The contexts over memory are the desktop's (memory_dc.cpp).
	for (const auto name : system_export_names("gdi32.dll"))
		if (name.starts_with("D3DKMT") && !name.ends_with("DCFromMemory") && !registry.has(name))
			registry.add(name, 1, [](ApiCall &call) { call.ret(not_supported); });
}

}
