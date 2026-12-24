#pragma once

#include <array>
#include <cstdint>

namespace raven {

struct CpuidLeaf {
	uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
};

// What the processor offers the guest, as the cpuid and xgetbv instructions answer it there. The backend that runs guest code fills
// it, and whatever else tells a program about its processor answers from it, so the instructions and the system agree.
struct ProcessorProfile {
	// Leaves 1, 7 (its first part) and 0x80000001.
	CpuidLeaf features, structured, extended;
	// The state components the system keeps for a thread; zero on a processor without XSAVE.
	uint64_t xcr0 = 0;
	// Where each component of xcr0 lies in an XSAVE area of the standard form, and the size of the whole area.
	struct StateComponent {
		uint32_t offset = 0, size = 0;
	};
	std::array<StateComponent, 64> components{};
	uint32_t state_size = 0;

	// The state components a CONTEXT carries: x87, SSE and, where the processor has them, the upper halves of the YMM registers.
	uint64_t context_components() const;
	// The answer of IsProcessorFeaturePresent for one of the PF_* numbers.
	bool feature_present(uint32_t number) const;
};

// The profile of the processor this host runs on, for guests that run on it directly.
ProcessorProfile host_processor_profile();

}
