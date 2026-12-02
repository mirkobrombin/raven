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
class GpuShare : public KernelObject {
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

private:
	const int descriptor;
	mutable std::mutex lock;
	std::vector<uint8_t> data;
};

}
