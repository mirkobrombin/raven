#pragma once

#include "environment.h"
#include "pe/module_set.h"
#include <functional>

namespace raven {

class NativeHeap {
public:
	NativeHeap(NativeProcess &process, NativeEnvironment &environment, ModuleSet &modules, const PEImage &entry);
	void initialize(std::function<NativeResult(uint64_t,std::span<const uint64_t>)> invoke);
	bool dispatch(std::string_view name);
	static std::span<const std::string_view> nt_exports();
	// LocalAlloc blocks for host handlers, which the guest RTL keeps with the program's own: allocate takes LMEM_ flags and returns zero when the
	// heap is exhausted or absent; release and block_size take a handle or a block, block_size answering UINT64_MAX for neither; data is the
	// block a handle stands for.
	bool available() const { return bool(invoke); }
	uint64_t allocate(uint32_t flags, uint64_t size);
	bool release(uint64_t handle);
	uint64_t block_size(uint64_t handle);
	uint64_t data(uint64_t handle);

private:
	NativeProcess &process;
	NativeEnvironment &environment;
	ModuleSet &modules;
	const PEImage &entry;
	std::function<NativeResult(uint64_t,std::span<const uint64_t>)> invoke;
	uint64_t call(std::string_view name, std::span<const uint64_t> arguments);
};

}
