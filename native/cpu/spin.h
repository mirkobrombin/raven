#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <x86intrin.h>

namespace raven::spin {

// The cycles one round of a wait takes: a pause and a look at a word. A pause lasts some 40 cycles on AMD's processors and on Intel's
// until 2015, and 140 on Intel's since.
inline uint64_t round_cycles()
{
	static const uint64_t cycles = [] {
		constexpr unsigned rounds = 16;
		uint64_t least = UINT64_MAX;
		// An interrupt makes a measure longer, never shorter.
		for (unsigned trial = 0; trial < 4; ++trial) {
			const uint64_t since = __rdtsc();
			for (unsigned round = 0; round < rounds; ++round)
				__builtin_ia32_pause();
			least = std::min<uint64_t>(least, (__rdtsc() - since) / rounds);
		}
		return least;
	}();
	return cycles;
}

// How many rounds take as long here as `wanted` do where a pause is short. A wait worth its processor time lasts about as long as the
// sleep and the wake it saves, which are as long whatever a pause takes.
inline unsigned rounds(unsigned wanted)
{
	constexpr uint64_t brief = 48;
	return unsigned(std::max<uint64_t>(1, wanted * brief / std::max(brief, round_cycles())));
}

// Makes the rounds written in code, whose field ends at `end`, those of this processor.
inline void fit(std::span<uint8_t> code, size_t end)
{
	uint32_t count = 0;
	std::memcpy(&count, code.data() + end - sizeof count, sizeof count);
	count = rounds(count);
	std::memcpy(code.data() + end - sizeof count, &count, sizeof count);
}

}
