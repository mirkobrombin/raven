// What a profile answers for the features Windows numbers, whichever backend filled it.
#include "processor_profile.h"

#include <iostream>
#include <stdexcept>

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

int main()
{
	try {
		raven::ProcessorProfile bare;
		check(!bare.feature_present(2) && !bare.feature_present(10) && !bare.feature_present(17) && bare.context_components() == 3,
			"an empty profile offers instructions");
		check(bare.feature_present(12) && bare.feature_present(23), "what Raven provides depends on the processor");
		raven::ProcessorProfile eight = bare, sixteen = bare;
		eight.features.edx = 1U << 8;
		check(eight.feature_present(2) && !eight.feature_present(14), "CMPXCHG8B is not PF_COMPARE_EXCHANGE_DOUBLE");
		sixteen.features.ecx = 1U << 13;
		check(!sixteen.feature_present(2) && sixteen.feature_present(14), "CMPXCHG16B is not PF_COMPARE_EXCHANGE128");
		raven::ProcessorProfile wide;
		wide.features.ecx = 1U << 26 | 1U << 27 | 1U << 28;
		wide.structured.ebx = 1U << 5 | 1U << 16;
		check(wide.feature_present(17) && !wide.feature_present(39) && !wide.feature_present(40), "AVX is offered though its state is not kept");
		wide.xcr0 = 7;
		check(wide.feature_present(39) && wide.feature_present(40) && wide.context_components() == 7, "AVX is missing though its state is kept");
		wide.xcr0 = 0xe7;
		check(!wide.feature_present(41) && wide.context_components() == 7, "a context is said to carry AVX-512");
		check(!wide.feature_present(64) && !wide.feature_present(~0U), "a number past the table is a feature");
		std::cout << "The processor features Windows numbers follow the profile\n";
		return 0;
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}
