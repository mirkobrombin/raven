#include "processor_profile.h"

namespace raven {

namespace {

constexpr uint32_t shared_features = 64;

bool bit(uint32_t word, unsigned index)
{
	return word >> index & 1;
}

}

uint64_t ProcessorProfile::context_components() const
{
	return xcr0 & 4 ? 7 : 3;
}

bool ProcessorProfile::feature_present(uint32_t number) const
{
	if (number >= shared_features)
		return false;
	const bool avx = bit(features.ecx, 28) && context_components() & 4;
	switch (number) {
	case 2: return bit(features.edx, 8);
	case 3: return bit(features.edx, 23);
	case 6: return bit(features.edx, 24) && bit(features.edx, 25);
	case 7: return bit(extended.edx, 31);
	case 8: return bit(features.edx, 4);
	case 9: return bit(features.edx, 6);
	case 10: return bit(features.edx, 26);
	// Every processor with long mode can treat denormals as zero.
	case 11: return bit(features.edx, 26) && bit(extended.edx, 29);
	// Raven's own: pages that do not execute, second level address translation and fast fail.
	case 12: case 20: case 23: return true;
	case 13: return bit(features.ecx, 0);
	case 14: return bit(features.ecx, 13);
	case 17: return bit(features.ecx, 27);
	case 22: return bit(structured.ebx, 0);
	case 28: return bit(features.ecx, 30);
	case 32: return bit(extended.edx, 27);
	case 33: return bit(structured.ecx, 22);
	case 35: return bit(extended.ecx, 29);
	case 36: return bit(features.ecx, 9);
	case 37: return bit(features.ecx, 19);
	case 38: return bit(features.ecx, 20);
	case 39: return avx;
	case 40: return avx && bit(structured.ebx, 5);
	// AVX-512 (41) stays absent: a CONTEXT does not carry its registers.
	case 42: return bit(structured.ebx, 9);
	case 60: return bit(structured.ebx, 8);
	default: return false;
	}
}

}
