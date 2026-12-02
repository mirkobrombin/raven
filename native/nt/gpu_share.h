#pragma once

#include "objects.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace raven {

// GPU memory that one device shares with others, as Windows names it: by an NT handle (a DxgkSharedResource object) or by a global
// D3DKMT number. The host driver exports the memory as an opaque file descriptor, which the object owns and lends a copy of to each
// device that imports it. The runtime's private data is the description of the resource that the Direct3D runtime that made it keeps
// with it (D3DKMTEscape) and hands to the runtimes that open it.
class GpuShare : public KernelObject, public std::enable_shared_from_this<GpuShare> {
public:
	explicit GpuShare(int descriptor);
	~GpuShare() override;
	GpuShare(const GpuShare &) = delete;
	GpuShare &operator=(const GpuShare &) = delete;

	std::u16string_view type_name() const override { return u"DxgkSharedResource"; }
	uint32_t default_access() const override { return 0x1f0001; }

	// A new descriptor of the memory, which the caller owns; -1 when none can be made.
	int duplicate() const;
	std::vector<uint8_t> runtime_data() const;
	void set_runtime_data(std::vector<uint8_t> data);
	// The resource's global D3DKMT number, given on first asking: a value with bit 30 set, as programs tell global handles from NT
	// handles by it.
	uint32_t global();

private:
	const int descriptor;
	mutable std::mutex lock;
	std::vector<uint8_t> data;
	uint32_t number = 0;
};

// The LUID of the one display adapter the host's devices run on, as D3DKMT and the Vulkan devices report it.
constexpr uint64_t gpu_adapter_luid = 0x52415645;

// The resource a global number stands for while it lives; null for any other number.
std::shared_ptr<GpuShare> global_gpu_share(uint32_t number);

}
