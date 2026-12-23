#include "runtime.h"
#include "x86_avx_check.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace raven::translate;

namespace {

class Snippets final : public GuestMemory {
public:
	std::vector<uint8_t> bytes = std::vector<uint8_t>(4 << 20);
	size_t used = 0;
	uint64_t add(const std::vector<uint8_t> &code)
	{
		const uint64_t address = reinterpret_cast<uint64_t>(bytes.data()) + used;
		std::memcpy(bytes.data() + used, code.data(), code.size());
		used += (code.size() + 15) & ~size_t(15);
		return address;
	}
	std::span<const uint8_t> code(uint64_t address) const override
	{
		const uint64_t start = reinterpret_cast<uint64_t>(bytes.data());
		if (address < start || address >= start + used)
			return {};
		return {reinterpret_cast<const uint8_t *>(address), static_cast<size_t>(start + used - address)};
	}
	bool is_native(uint64_t) const override { return false; }
	void write(uint64_t address, const void *from, size_t size) override { std::memcpy(reinterpret_cast<void *>(address), from, size); }
	void read(uint64_t address, void *into, size_t size) const override
	{
		std::memcpy(into, reinterpret_cast<const void *>(address), size);
	}
	void watch_code(uint64_t, size_t, bool) override {}
	size_t watch_granule() const override { return 4096; }
};

}

// Every case runs under the translator in this process and, through x86_avx_oracle, on Rosetta, held to an x86 CPU where the two
// differ (testdata/x86_avx_silicon.txt); both must leave the same registers, YMM registers, flags, MXCSR and memory.
int main(int argc, char **argv)
{
	if (argc != 3) {
		std::fprintf(stderr, "usage: x86_avx_test ORACLE_RESULTS SILICON_RESULTS\n");
		return 2;
	}
	std::vector<avx_oracle::Case> cases = avx_oracle::read_cases(argv[1]);
	if (cases.empty()) {
		std::fprintf(stderr, "cannot read %s\n", argv[1]);
		return 2;
	}
	if (avx_oracle::apply_silicon(cases, argv[2]) < 0) {
		std::fprintf(stderr, "cannot apply %s\n", argv[2]);
		return 2;
	}
	// Both orderings this process can run: their vector accesses take different barriers.
	size_t failures = 0;
	for (const MemoryOrdering ordering : {MemoryOrdering::rcpc, MemoryOrdering::barriers}) {
		Snippets memory;
		JitCodeCache cache(64 << 20);
		TranslatorOptions options;
		options.ordering = ordering;
		Runtime runtime(memory, cache, options);
		std::vector<uint8_t> stack(1 << 16);
		alignas(32) uint8_t buffer[256];
		avx_oracle::Report report;
		report.first = cases.data();
		for (const avx_oracle::Case &item : cases) {
			const uint64_t address = memory.add(item.code);
			CpuState &state = runtime.state();
			avx_oracle::load(state, item.input);
			std::memcpy(buffer, item.input.buffer, sizeof buffer);
			state.gpr[rsp] = reinterpret_cast<uint64_t>(stack.data() + stack.size());
			state.gpr[r15] = reinterpret_cast<uint64_t>(buffer);
			const uint64_t runs = runtime.stats().runs - runtime.stats().lookup_misses;
			const RunResult result = runtime.call(address);
			const uint64_t entered = runtime.stats().runs - runtime.stats().lookup_misses - runs;
			std::string problem;
			if (result.reason != ExitReason::returned)
				problem = "did not return (exit " + std::to_string(static_cast<unsigned>(result.reason)) + ")";
			else
				problem = avx_oracle::compare(item, state, buffer);
			// Once, besides the times the ret of a case misses the lookup table.
			if (problem.empty() && entered > 1)
				problem = "entered translated code " + std::to_string(entered) + " times";
			report.add(item, problem, state);
		}
		report.print(ordering == MemoryOrdering::rcpc ? "in process, LDAPR/STLR" : "in process, barriers");
		failures += report.failures;
	}
	std::printf("%zu cases, %zu failures\n", cases.size() * 2, failures);
	return failures == 0 ? 0 : 1;
}
