#include "processor_profile.h"

#include <cpuid.h>
#include <sys/auxv.h>

namespace raven {

namespace {

CpuidLeaf leaf(uint32_t number, uint32_t part = 0)
{
	CpuidLeaf answer;
	if (number <= __get_cpuid_max(number & 0x80000000U, nullptr))
		__cpuid_count(number, part, answer.eax, answer.ebx, answer.ecx, answer.edx);
	return answer;
}

uint64_t enabled_components()
{
	uint32_t low, high;
	__asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
	return uint64_t(high) << 32 | low;
}

}

ProcessorProfile host_processor_profile()
{
	ProcessorProfile profile;
	profile.features = leaf(1);
	profile.structured = leaf(7);
	profile.extended = leaf(0x80000001U);
	// The processor may have RDFSBASE and its family while the kernel keeps them off (HWCAP2_FSGSBASE).
	if (!(getauxval(AT_HWCAP2) & 2))
		profile.structured.ebx &= ~1U;
	if (!(profile.features.ecx >> 27 & 1))
		return profile;
	profile.xcr0 = enabled_components();
	profile.state_size = leaf(0xd).ebx;
	profile.components[0] = {0, 160};
	profile.components[1] = {160, 256};
	for (uint32_t index = 2; index < profile.components.size(); ++index)
		if (profile.xcr0 >> index & 1) {
			const auto component = leaf(0xd, index);
			profile.components[index] = {component.ebx, component.eax};
		}
	return profile;
}

}
