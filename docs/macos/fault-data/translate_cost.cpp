// What a block's origins cost translate_block (docs/macos/translation.md): sweeps the code sections of a PE file and prints, for each
// run, the thread's CPU time, and the size of the code and of the origins. It also builds against a tree whose TranslatedBlock has none.
//   clang++ -std=c++20 -O2 -I native/translate -I native docs/macos/fault-data/translate_cost.cpp \
//       build-macos-hvf/translate/libraven_translate.a -o translate_cost && ./translate_cost IMAGE RUNS
#include "translator.h"
#include "x86_decoder.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <vector>

using namespace raven::translate;

template<typename Block> auto origins(const Block &block, int) -> decltype(block.origins.size()) { return block.origins.size(); }
template<typename Block> size_t origins(const Block &, long) { return 0; }

static double cpu_ns()
{
	timespec now;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
	return double(now.tv_sec) * 1e9 + double(now.tv_nsec);
}

int main(int argc, char **argv)
{
	if (argc != 3)
		return 2;
	std::ifstream in(argv[1], std::ios::binary);
	const std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), {});
	const auto field = [&]<typename T>(size_t at, T value) { std::memcpy(&value, &file.at(at), sizeof value); return value; };
	const size_t header = field(0x3c, uint32_t());
	const size_t sections = header + 24 + field(header + 20, uint16_t());
	std::vector<std::span<const uint8_t>> code;
	for (size_t i = 0; i < field(header + 6, uint16_t()); ++i) {
		const size_t section = sections + 40 * i;
		if (field(section + 36, uint32_t()) & 0x20000000u)
			code.push_back(std::span(file).subspan(field(section + 20, uint32_t()),
				std::min(field(section + 8, uint32_t()), field(section + 16, uint32_t()))));
	}
	for (const MemoryOrdering ordering : {MemoryOrdering::hardware, MemoryOrdering::rcpc})
		for (int run = 0; run < std::atoi(argv[2]); ++run) {
			TranslatorOptions options;
			options.ordering = ordering;
			TranslationStats stats;
			size_t bytes = 0;
			const double start = cpu_ns();
			for (const auto &section : code)
				for (size_t at = 0; at < section.size();) {
					const TranslatedBlock block = translate_block(section.subspan(at), 0x140001000 + at, options, stats);
					bytes += origins(block, 0);
					at += block.guest_size ? block.guest_size : std::max<size_t>(decode(section.subspan(at), at).length, 1);
				}
			std::printf("%s run %d: %.1f ns per block, %llu blocks, %llu instructions, %llu host words, %zu bytes of origins\n",
				ordering == MemoryOrdering::rcpc ? "rcpc" : "hardware", run, (cpu_ns() - start) / double(stats.blocks),
				static_cast<unsigned long long>(stats.blocks), static_cast<unsigned long long>(stats.guest_instructions),
				static_cast<unsigned long long>(stats.host_words), bytes);
		}
	return 0;
}
